#include "daw/io/midi_importer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace daw::io {
namespace {

using core::Tick;

// ---- shared helpers ----

struct PendingNote {
    Tick startTick = 0;
    int velocity = 0;
};

struct TempNote {
    Tick startTick = 0;
    Tick endTick = 0;
    int pitch = 0;
    int velocity = 0;
    int channel = 0;
};

Tick convertTick(Tick tick, int sourcePpq, int projectPpq) {
    const long double scaled = static_cast<long double>(tick) *
                               static_cast<long double>(projectPpq) /
                               static_cast<long double>(sourcePpq);
    return static_cast<Tick>(std::llround(scaled));
}

void addWarning(ImportReport& report, std::string message) {
    report.warnings.push_back(std::move(message));
}

// Strict RFC 3629 check: rejects overlong forms, surrogates, code points above U+10FFFF,
// truncated sequences and lone continuation bytes. ProjectJson writes strings verbatim,
// so a non-UTF-8 track name would produce a project file that cannot be parsed back.
bool isValidUtf8(std::string_view text) {
    std::size_t i = 0;
    const std::size_t size = text.size();
    while (i < size) {
        const auto lead = static_cast<std::uint8_t>(text[i]);
        if (lead < 0x80) {
            ++i;
            continue;
        }
        std::size_t length = 0;
        std::uint32_t codePoint = 0;
        std::uint32_t minimum = 0;
        if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            codePoint = lead & 0x1FU;
            minimum = 0x80U;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            codePoint = lead & 0x0FU;
            minimum = 0x800U;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            codePoint = lead & 0x07U;
            minimum = 0x10000U;
        } else {
            return false;
        }
        if (size - i < length) return false;
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<std::uint8_t>(text[i + k]);
            if ((next & 0xC0U) != 0x80U) return false;
            codePoint = (codePoint << 6) | (next & 0x3FU);
        }
        if (codePoint < minimum || codePoint > 0x10FFFFU) return false;
        if (codePoint >= 0xD800U && codePoint <= 0xDFFFU) return false;
        i += length;
    }
    return true;
}

template <typename T, typename TickFn>
void sortAndDedupeByTick(std::vector<T>& events, TickFn tickOf) {
    std::stable_sort(events.begin(), events.end(), [&](const T& left, const T& right) {
        return tickOf(left) < tickOf(right);
    });
    std::vector<T> deduped;
    deduped.reserve(events.size());
    for (const auto& event : events) {
        if (!deduped.empty() && tickOf(deduped.back()) == tickOf(event)) {
            deduped.back() = event;
        } else {
            deduped.push_back(event);
        }
    }
    events = std::move(deduped);
}

bool isPerformanceEvent(const ChannelEvent& event) {
    switch (event.kind) {
        case ChannelEventKind::NoteOn:
            return event.data2 > 0;
        case ChannelEventKind::ControlChange:
        case ChannelEventKind::PitchBend:
        case ChannelEventKind::PolyPressure:
        case ChannelEventKind::ChannelPressure:
            return true;
        case ChannelEventKind::NoteOff:
        case ChannelEventKind::ProgramChange:
            return false;
    }
    return false;
}

std::optional<core::ControlEvent> makeControlEvent(const ChannelEvent& event) {
    core::ControlEvent control;
    control.tick = event.tick;
    control.channel = event.channel;

    switch (event.kind) {
        case ChannelEventKind::ControlChange:
            control.type = core::ControlEventType::ControlChange;
            control.number = event.data1;
            control.value = event.data2;
            return control;
        case ChannelEventKind::ProgramChange:
            control.type = core::ControlEventType::ProgramChange;
            control.program = event.data1;
            return control;
        case ChannelEventKind::PitchBend:
            control.type = core::ControlEventType::PitchBend;
            control.value = (event.data2 << 7) | event.data1;
            return control;
        case ChannelEventKind::PolyPressure:
            control.type = core::ControlEventType::PolyPressure;
            control.number = event.data1;
            control.value = event.data2;
            return control;
        case ChannelEventKind::ChannelPressure:
            control.type = core::ControlEventType::ChannelPressure;
            control.value = event.data1;
            return control;
        case ChannelEventKind::NoteOn:
        case ChannelEventKind::NoteOff:
            return std::nullopt;
    }
    return std::nullopt;
}

void collectGlobalMeta(const SmfFile& smf, core::Project& project, ImportReport& report) {
    std::vector<core::TempoEvent> tempos;
    std::vector<core::TimeSignatureEvent> timeSignatures;
    std::vector<core::KeySignatureEvent> keySignatures;

    for (const auto& track : smf.tracks) {
        report.sysexEvents += track.sysexCount;
        for (const auto& meta : track.metaEvents) {
            const Tick tick = convertTick(meta.tick, smf.ppq, project.ppq);
            switch (meta.type) {
                case 0x51: {
                    if (meta.data.size() != 3U) {
                        addWarning(report, "tempo meta event has unexpected length; skipped");
                        break;
                    }
                    const int microseconds =
                        (static_cast<int>(meta.data[0]) << 16) |
                        (static_cast<int>(meta.data[1]) << 8) |
                        static_cast<int>(meta.data[2]);
                    if (microseconds <= 0) {
                        addWarning(report, "tempo meta event has non-positive value; skipped");
                        break;
                    }
                    tempos.push_back(core::TempoEvent{tick, microseconds});
                    break;
                }
                case 0x58: {
                    if (meta.data.size() < 4U) {
                        addWarning(report, "time-signature meta event has unexpected length; skipped");
                        break;
                    }
                    const int numerator = static_cast<int>(meta.data[0]);
                    const int exponent = static_cast<int>(meta.data[1]);
                    if (numerator <= 0 || exponent > 15) {
                        addWarning(report, "time-signature meta event has invalid values; skipped");
                        break;
                    }
                    timeSignatures.push_back(core::TimeSignatureEvent{
                        tick, numerator, 1 << exponent});
                    break;
                }
                case 0x59: {
                    if (meta.data.size() < 2U) {
                        addWarning(report, "key-signature meta event has unexpected length; skipped");
                        break;
                    }
                    const int sharpsFlats = static_cast<int>(static_cast<std::int8_t>(meta.data[0]));
                    if (sharpsFlats < -7 || sharpsFlats > 7) {
                        addWarning(report, "key-signature meta event has invalid value; skipped");
                        break;
                    }
                    keySignatures.push_back(core::KeySignatureEvent{tick, sharpsFlats, meta.data[1] != 0});
                    break;
                }
                case 0x03:
                case 0x2F:
                    break;
                default:
                    ++report.unknownMetaEvents;
                    break;
            }
        }
    }

    sortAndDedupeByTick(tempos, [](const core::TempoEvent& e) { return e.tick; });
    if (tempos.empty() || tempos.front().tick > 0) {
        tempos.insert(tempos.begin(), core::TempoEvent{0, 500000});
    }

    sortAndDedupeByTick(timeSignatures, [](const core::TimeSignatureEvent& e) { return e.tick; });
    if (timeSignatures.empty() || timeSignatures.front().tick > 0) {
        timeSignatures.insert(timeSignatures.begin(), core::TimeSignatureEvent{0, 4, 4});
    }

    sortAndDedupeByTick(keySignatures, [](const core::KeySignatureEvent& e) { return e.tick; });

    project.tempoMap = std::move(tempos);
    project.timeSignatures = std::move(timeSignatures);
    project.keySignatures = std::move(keySignatures);
}

// ---- exporter helpers ----

void appendU16(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendVlq(std::vector<std::uint8_t>& out, std::uint32_t value) {
    std::uint8_t buffer[4] = {0, 0, 0, 0};
    int count = 0;
    do {
        buffer[count++] = static_cast<std::uint8_t>(value & 0x7F);
        value >>= 7;
    } while (value != 0);
    while (count > 0) {
        --count;
        std::uint8_t byte = buffer[count];
        if (count > 0) byte |= 0x80;
        out.push_back(byte);
    }
}

void appendTag(std::vector<std::uint8_t>& out, const char* tag) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(tag[i]));
}

// One outbound SMF event before delta encoding.
struct OutEvent {
    Tick tick = 0;
    int priority = 0;
    std::vector<std::uint8_t> bytes;
};

void addMetaEvent(std::vector<OutEvent>& out, Tick tick, int priority, int type, const std::vector<std::uint8_t>& data) {
    OutEvent event;
    event.tick = tick;
    event.priority = priority;
    event.bytes.push_back(0xFF);
    event.bytes.push_back(static_cast<std::uint8_t>(type));
    appendVlq(event.bytes, static_cast<std::uint32_t>(data.size()));
    event.bytes.insert(event.bytes.end(), data.begin(), data.end());
    out.push_back(std::move(event));
}

void addChannelEvent(std::vector<OutEvent>& out, Tick tick, int priority, const std::vector<std::uint8_t>& bytes) {
    OutEvent event;
    event.tick = tick;
    event.priority = priority;
    event.bytes = bytes;
    out.push_back(std::move(event));
}

void addControlEvent(std::vector<OutEvent>& out, const core::ControlEvent& control) {
    const int base = 0x00 | control.channel;
    switch (control.type) {
        case core::ControlEventType::ControlChange:
            addChannelEvent(out, control.tick, 1,
                {static_cast<std::uint8_t>(0xB0 | base),
                 static_cast<std::uint8_t>(control.number),
                 static_cast<std::uint8_t>(control.value)});
            break;
        case core::ControlEventType::ProgramChange:
            addChannelEvent(out, control.tick, 1,
                {static_cast<std::uint8_t>(0xC0 | base),
                 static_cast<std::uint8_t>(control.program)});
            break;
        case core::ControlEventType::PitchBend:
            addChannelEvent(out, control.tick, 1,
                {static_cast<std::uint8_t>(0xE0 | base),
                 static_cast<std::uint8_t>(control.value & 0x7F),
                 static_cast<std::uint8_t>((control.value >> 7) & 0x7F)});
            break;
        case core::ControlEventType::PolyPressure:
            addChannelEvent(out, control.tick, 1,
                {static_cast<std::uint8_t>(0xA0 | base),
                 static_cast<std::uint8_t>(control.number),
                 static_cast<std::uint8_t>(control.value)});
            break;
        case core::ControlEventType::ChannelPressure:
            addChannelEvent(out, control.tick, 1,
                {static_cast<std::uint8_t>(0xD0 | base),
                 static_cast<std::uint8_t>(control.value)});
            break;
    }
}

void addTrackName(std::vector<OutEvent>& out, const std::string& name) {
    addMetaEvent(out, 0, 0, 0x03, std::vector<std::uint8_t>(name.begin(), name.end()));
}

void addTimelineEvents(std::vector<OutEvent>& out, const core::Project& project) {
    for (const auto& tempo : project.tempoMap) {
        const int value = tempo.microsecondsPerQuarter;
        addMetaEvent(out, tempo.tick, 0, 0x51, {
            static_cast<std::uint8_t>((value >> 16) & 0xFF),
            static_cast<std::uint8_t>((value >> 8) & 0xFF),
            static_cast<std::uint8_t>(value & 0xFF),
        });
    }
    for (const auto& signature : project.timeSignatures) {
        int exponent = 0;
        int denominator = signature.denominator;
        while (denominator > 1) {
            denominator >>= 1;
            ++exponent;
        }
        addMetaEvent(out, signature.tick, 0, 0x58, {
            static_cast<std::uint8_t>(signature.numerator),
            static_cast<std::uint8_t>(exponent),
            24,
            8,
        });
    }
    for (const auto& key : project.keySignatures) {
        addMetaEvent(out, key.tick, 0, 0x59, {
            static_cast<std::uint8_t>(key.sharpsFlats & 0xFF),
            static_cast<std::uint8_t>(key.minor ? 1 : 0),
        });
    }
}

std::vector<std::uint8_t> encodeTrack(std::vector<OutEvent>& events) {
    std::stable_sort(events.begin(), events.end(), [](const OutEvent& left, const OutEvent& right) {
        if (left.tick != right.tick) return left.tick < right.tick;
        return left.priority < right.priority;
    });

    std::vector<std::uint8_t> body;
    Tick lastTick = 0;
    for (const auto& event : events) {
        const Tick delta = event.tick - lastTick;
        if (delta < 0 || delta > core::kMaxTick) {
            throw std::runtime_error("SMF export: delta time out of range");
        }
        appendVlq(body, static_cast<std::uint32_t>(delta));
        body.insert(body.end(), event.bytes.begin(), event.bytes.end());
        lastTick = event.tick;
    }
    // End of track.
    appendVlq(body, 0);
    body.push_back(0xFF);
    body.push_back(0x2F);
    body.push_back(0x00);

    std::vector<std::uint8_t> chunk;
    appendTag(chunk, "MTrk");
    appendU32(chunk, static_cast<std::uint32_t>(body.size()));
    chunk.insert(chunk.end(), body.begin(), body.end());
    return chunk;
}

Tick clipContentLength(const core::Clip& clip) {
    Tick end = 0;
    for (const auto& note : clip.notes) end = std::max(end, note.startTick + note.durationTicks);
    // Each control event occupies [tick, tick + 1) so it stays inside the half-open clip window.
    for (const auto& control : clip.controlEvents) end = std::max(end, control.tick + 1);
    return end;
}

}  // namespace

ImportResult importSmf(const SmfFile& smf) {
    ImportResult result;
    auto& project = result.project;
    auto& report = result.report;

    project.ppq = core::kProjectPpq;
    report.sourceFormat = smf.format;
    report.sourcePpq = smf.ppq;
    report.projectPpq = project.ppq;
    report.smfTracks = static_cast<int>(smf.tracks.size());

    if (smf.ppq <= 0) {
        throw std::runtime_error("MIDI import: source PPQ must be positive");
    }
    if (project.ppq % smf.ppq != 0) {
        addWarning(report,
                   "source PPQ " + std::to_string(smf.ppq) +
                       " does not divide project PPQ " + std::to_string(project.ppq) +
                       "; tick rounding may occur");
    }

    collectGlobalMeta(smf, project, report);

    for (std::size_t trackIndex = 0; trackIndex < smf.tracks.size(); ++trackIndex) {
        const auto& smfTrack = smf.tracks[trackIndex];
        bool hasContent = false;
        for (const auto& event : smfTrack.channelEvents) {
            if (isPerformanceEvent(event)) {
                hasContent = true;
                break;
            }
        }
        if (!hasContent) {
            // A track made only of meta/NoteOff/ProgramChange events carries no music.
            // ProgramChange is kept as a control event, so check for that explicitly.
            for (const auto& event : smfTrack.channelEvents) {
                if (event.kind == ChannelEventKind::ProgramChange) {
                    hasContent = true;
                    break;
                }
            }
        }
        if (!hasContent) {
            ++report.skippedTracks;
            continue;
        }

        std::array<std::map<int, std::deque<PendingNote>>, 16> openNotes;
        std::vector<TempNote> tempNotes;
        std::vector<core::ControlEvent> tempControls;
        int unmatchedOffs = 0;
        int unmatchedOns = 0;

        for (const auto& event : smfTrack.channelEvents) {
            if (event.channel < 0 || event.channel >= 16) {
                addWarning(report,
                           "SMF track " + std::to_string(trackIndex + 1) +
                               ": channel out of range; event skipped");
                continue;
            }
            const auto channel = static_cast<std::size_t>(event.channel);

            if (event.kind == ChannelEventKind::NoteOn && event.data2 > 0) {
                openNotes[channel][event.data1].push_back(PendingNote{event.tick, event.data2});
                continue;
            }
            if (event.kind == ChannelEventKind::NoteOff ||
                (event.kind == ChannelEventKind::NoteOn && event.data2 == 0)) {
                auto& queue = openNotes[channel][event.data1];
                if (!queue.empty()) {
                    const PendingNote pending = queue.front();
                    queue.pop_front();
                    tempNotes.push_back(TempNote{
                        pending.startTick, event.tick, event.data1, pending.velocity, event.channel});
                } else {
                    ++unmatchedOffs;
                }
                continue;
            }

            const auto control = makeControlEvent(event);
            if (control) tempControls.push_back(*control);
        }

        for (int channel = 0; channel < 16; ++channel) {
            for (auto& entry : openNotes[static_cast<std::size_t>(channel)]) {
                for (const auto& pending : entry.second) {
                    Tick endTick = smfTrack.lastTick;
                    if (endTick < pending.startTick) endTick = pending.startTick;
                    tempNotes.push_back(TempNote{
                        pending.startTick, endTick, entry.first, pending.velocity, channel});
                    ++unmatchedOns;
                }
            }
        }

        if (tempNotes.empty() && tempControls.empty()) {
            ++report.skippedTracks;
            continue;
        }

        core::Track track;
        track.id = core::allocateId(project, core::IdKind::Track);
        const std::string defaultName = "Track " + std::to_string(trackIndex + 1);
        if (smfTrack.name.empty()) {
            track.name = defaultName;
        } else if (isValidUtf8(smfTrack.name)) {
            track.name = smfTrack.name;
        } else {
            track.name = defaultName;
            addWarning(report,
                       "SMF track " + std::to_string(trackIndex + 1) +
                           ": non-UTF-8 track name replaced with \"" + defaultName + "\"");
        }

        std::vector<core::Note> notes;
        for (const auto& temp : tempNotes) {
            const Tick start = convertTick(temp.startTick, smf.ppq, project.ppq);
            Tick end = convertTick(temp.endTick, smf.ppq, project.ppq);
            if (end < start) end = start;
            core::Note note;
            note.pitch = temp.pitch;
            note.velocity = temp.velocity;
            note.channel = temp.channel;
            note.startTick = start;
            note.durationTicks = end - start;
            notes.push_back(note);
        }
        std::vector<core::ControlEvent> controls;
        for (auto control : tempControls) {
            control.tick = convertTick(control.tick, smf.ppq, project.ppq);
            controls.push_back(control);
        }
        core::sortNotes(notes);
        core::sortControlEvents(controls);

        Tick clipStart = core::kMaxTick;
        for (const auto& note : notes) clipStart = std::min(clipStart, note.startTick);
        for (const auto& control : controls) clipStart = std::min(clipStart, control.tick);

        core::Clip clip;
        clip.id = core::allocateId(project, core::IdKind::Clip);
        clip.startTick = clipStart;
        // Source events are absolute; the clip stores them relative to its earliest event.
        for (auto& note : notes) {
            note.id = core::allocateId(project, core::IdKind::Note);
            note.startTick -= clipStart;
            clip.notes.push_back(std::move(note));
        }
        for (auto& control : controls) {
            control.id = core::allocateId(project, core::IdKind::ControlEvent);
            control.tick -= clipStart;
            clip.controlEvents.push_back(std::move(control));
        }
        clip.lengthTicks = std::min(clipContentLength(clip), core::kMaxTick - clipStart);
        track.clips.push_back(std::move(clip));
        project.tracks.push_back(std::move(track));

        ++report.dawTracks;
        report.notes += static_cast<int>(tempNotes.size());
        report.controlEvents += static_cast<int>(tempControls.size());

        if (unmatchedOffs > 0) {
            report.unmatchedNoteOffs += unmatchedOffs;
            addWarning(report,
                       "SMF track " + std::to_string(trackIndex + 1) + ": " +
                           std::to_string(unmatchedOffs) +
                           " note-off event(s) without matching note-on");
        }
        if (unmatchedOns > 0) {
            report.unmatchedNoteOns += unmatchedOns;
            addWarning(report,
                       "SMF track " + std::to_string(trackIndex + 1) + ": " +
                           std::to_string(unmatchedOns) +
                           " note-on event(s) closed at end of track");
        }
    }

    if (report.unknownMetaEvents > 0) {
        addWarning(report,
                   "skipped " + std::to_string(report.unknownMetaEvents) + " unknown meta event(s)");
    }
    if (report.sysexEvents > 0) {
        addWarning(report, "skipped " + std::to_string(report.sysexEvents) + " SysEx event(s)");
    }

    return result;
}

std::vector<std::uint8_t> exportSmf(const core::Project& project, ExportReport& report) {
    report = ExportReport{};

    const bool hasTracks = !project.tracks.empty();
    std::vector<std::vector<OutEvent>> trackEvents;
    if (hasTracks) {
        trackEvents.resize(project.tracks.size());
    } else {
        trackEvents.emplace_back();  // timeline-only track
    }

    // Timeline events go into the first MTrk.
    addTimelineEvents(trackEvents[0], project);

    for (std::size_t ti = 0; ti < project.tracks.size(); ++ti) {
        const auto& track = project.tracks[ti];
        auto& out = trackEvents[ti];
        addTrackName(out, track.name);

        for (const auto& clip : track.clips) {
            // SMF has no audio clips (docs/requirements.md v0.8.0 FR-2): skip them and count.
            if (clip.kind == core::ClipKind::Audio) {
                ++report.skippedAudioClips;
                continue;
            }
            // Clip events are stored relative to clip.startTick; SMF needs absolute ticks.
            for (const auto& control : clip.controlEvents) {
                core::ControlEvent absolute = control;
                absolute.tick += clip.startTick;
                addControlEvent(out, absolute);
                report.controlEvents += 1;
            }
            for (const auto& note : clip.notes) {
                const Tick startTick = clip.startTick + note.startTick;
                const Tick endTick = startTick + note.durationTicks;
                addChannelEvent(out, startTick, 2,
                    {static_cast<std::uint8_t>(0x90 | note.channel),
                     static_cast<std::uint8_t>(note.pitch),
                     static_cast<std::uint8_t>(note.velocity)});
                addChannelEvent(out, endTick, 3,
                    {static_cast<std::uint8_t>(0x80 | note.channel),
                     static_cast<std::uint8_t>(note.pitch),
                     0});
                report.notes += 1;
            }
        }
        report.tracks += 1;
    }

    std::vector<std::uint8_t> bytes;
    appendTag(bytes, "MThd");
    appendU32(bytes, 6);
    appendU16(bytes, 1);  // format 1
    appendU16(bytes, static_cast<std::uint32_t>(trackEvents.size()));
    appendU16(bytes, static_cast<std::uint32_t>(project.ppq));
    for (auto& events : trackEvents) {
        const auto chunk = encodeTrack(events);
        bytes.insert(bytes.end(), chunk.begin(), chunk.end());
    }
    return bytes;
}

}  // namespace daw::io
