#include "../src/core/ProjectState.hpp"
#include "../src/core/Transport.hpp"

#include <cassert>
#include <cmath>

int main() {
    using namespace smax::v2;

    ProjectState project;
    assert(project.channels().size() == 3);
    assert(project.channels()[0].name == "Track 1");
    assert(project.setMuted(2, true));
    assert(project.channels()[1].muted);
    assert(!project.setMuted(99, true));
    assert(project.setGainDb(1, 12.5f));
    assert(project.channels()[0].gainDb == 12.5f);
    assert(project.setGainDb(1, 99.0f));
    assert(project.channels()[0].gainDb == 20.0f);
    assert(!project.setGainDb(1, NAN));

    Transport transport;
    transport.setTempo(137.0);
    assert(transport.tempo() == 137.0);
    transport.setLoop(960, 960 * 8);
    transport.play();
    assert(transport.isPlaying());
    assert(transport.position() == 960);
    transport.advanceTicks(960);
    assert(transport.position() == 1920);
    transport.pause();
    transport.advanceTicks(960);
    assert(transport.position() == 1920);
    transport.play();
    transport.advanceTicks(960 * 20);
    assert(transport.position() == 960 + (960 * 21) % (960 * 7));
    transport.stop();
    assert(!transport.isPlaying());
    assert(transport.position() == 960);

    return 0;
}
