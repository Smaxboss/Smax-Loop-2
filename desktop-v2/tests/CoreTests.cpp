#include "../src/core/ProjectState.hpp"
#include "../src/core/Transport.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>

namespace {
int failures = 0;

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << "FAIL: " #condition " at line " << __LINE__ << '\\n'; \
        ++failures; \
    } \
} while (false)
}

int main() {
    using namespace smax::v2;

    ProjectState project;
    CHECK(project.channels().size() == 3);
    CHECK(project.channels()[0].name == "Track 1");
    CHECK(project.channels()[1].name == "Track 2");
    CHECK(project.channels()[2].name == "Track 3");
    CHECK(project.setMuted(2, true));
    CHECK(project.channels()[1].muted);
    CHECK(!project.setMuted(99, true));
    CHECK(project.setGainDb(1, 12.5f));
    CHECK(project.channels()[0].gainDb == 12.5f);
    CHECK(project.setGainDb(1, 99.0f));
    CHECK(project.channels()[0].gainDb == 20.0f);
    CHECK(project.setGainDb(1, -99.0f));
    CHECK(project.channels()[0].gainDb == -20.0f);
    CHECK(!project.setGainDb(1, NAN));

    Transport transport;
    CHECK(transport.tempo() == 120.0);
    transport.setTempo(137.0);
    CHECK(transport.tempo() == 137.0);
    transport.setTempo(999.0);
    CHECK(transport.tempo() == 240.0);
    transport.setTempo(10.0);
    CHECK(transport.tempo() == 40.0);
    transport.setTempo(NAN);
    CHECK(transport.tempo() == 40.0);

    transport.setLoop(960, 960 * 8);
    transport.play();
    CHECK(transport.isPlaying());
    CHECK(transport.position() == 960);
    transport.advanceTicks(960);
    CHECK(transport.position() == 1920);
    transport.pause();
    transport.advanceTicks(960);
    CHECK(transport.position() == 1920);
    transport.play();
    transport.advanceTicks(960 * 20);
    CHECK(transport.position() == 960 + (960 * 21) % (960 * 7));
    transport.seek(960 * 4);
    CHECK(transport.position() == 960 * 4);
    transport.seek(-100);
    CHECK(transport.position() == 960);
    transport.seek(960 * 100);
    CHECK(transport.position() == 960 * 8 - 1);

    const auto oldStart = transport.loopStart();
    const auto oldEnd = transport.loopEnd();
    transport.setLoop(100, 100);
    CHECK(transport.loopStart() == oldStart);
    CHECK(transport.loopEnd() == oldEnd);

    transport.stop();
    CHECK(!transport.isPlaying());
    CHECK(transport.position() == 960);

    // Exercise arithmetic near the signed 64-bit limit.
    Transport longTimeline;
    longTimeline.setLoop(0, INT64_MAX);
    longTimeline.seek(INT64_MAX - 1);
    longTimeline.play();
    longTimeline.advanceTicks(INT64_MAX - 1);
    CHECK(longTimeline.position() == INT64_MAX - 2);

    if (failures != 0) {
        std::cerr << failures << " core test(s) failed.\\n";
        return 1;
    }

    std::cout << "All Smax Loop core tests passed.\\n";
    return 0;
}
