#include "../ProjectModel.h"
#include "../src/TransportEngine.h"
#include <cassert>

int main() {
    using namespace smax;

    ProjectModel project;
    assert(project.channels().size() == 3);
    const auto channelId = project.addChannel("Bass", ChannelType::MidiInstrument);
    assert(project.channel(channelId) != nullptr);
    assert(project.setPatternLength(channelId, 8));
    assert(!project.setPatternLength(channelId, 0));

    ArrangementLoop loop{true, 2, 6, LoopRestartPolicy::RestartAllPatterns};
    TransportEngine transport;
    assert(transport.setLoop(loop));
    transport.play();
    assert(transport.positionTicks() == MusicalTimebase::barToTick(2));
    auto result = transport.advance(MusicalTimebase::barToTick(4));
    assert(result.looped);
    assert(result.tick == MusicalTimebase::barToTick(2));
    assert(transport.patternLocalTick(2) == 0);

    transport.seek(MusicalTimebase::barToTick(3));
    assert(transport.positionBar() == 3);
    transport.stop();
    assert(!transport.isPlaying());
    assert(transport.positionBar() == 2);

    return 0;
}
