// Every public header compiles on its own, includes what it uses, and pulls in nothing from Qt or the platform.
#include <pxs/c/pxs.h>
#include <pxs/core/animation/animation.h>
#include <pxs/core/animation/host.h>
#include <pxs/core/animation/registry.h>
#include <pxs/core/animation/signal_span.h>
#include <pxs/core/controls/control.h>
#include <pxs/core/controls/filter_runner.h>
#include <pxs/core/controls/hub.h>
#include <pxs/core/controls/list.h>
#include <pxs/core/controls/motion.h>
#include <pxs/core/dmx/sources.h>
#include <pxs/core/sequence/beat_clock.h>
#include <pxs/core/signal/test_signal.h>
#include <pxs/core/sequence/document.h>
#include <pxs/core/sequence/sequencer.h>
#include <pxs/core/sequence/timing_histogram.h>
#include <pxs/core/device/device.h>
#include <pxs/core/device/dmx_state.h>
#include <pxs/core/device/inputs.h>
#include <pxs/core/device/patching.h>
#include <pxs/core/device/routing.h>
#include <pxs/core/device/store.h>
#include <pxs/core/dmx/frame.h>
#include <pxs/core/dmx/output.h>
#include <pxs/core/feed/change_feed.h>
#include <pxs/core/feed/published.h>
#include <pxs/core/interaction/bridge.h>
#include <pxs/core/interaction/describe.h>
#include <pxs/core/interaction/onset_analysis.h>
#include <pxs/core/filter/filter.h>
#include <pxs/core/interaction/graph.h>
#include <pxs/core/interaction/interaction.h>
#include <pxs/core/interaction/onset.h>
#include <pxs/core/interaction/runner.h>
#include <pxs/core/mdns/mdns.h>
#include <pxs/core/midi/message.h>
#include <pxs/core/midi/ports.h>
#include <pxs/core/osc/codec.h>
#include <pxs/core/osc/names.h>
#include <pxs/core/oscquery/answer.h>
#include <pxs/core/oscquery/client.h>
#include <pxs/core/oscquery/description.h>
#include <pxs/core/oscquery/remote.h>
#include <pxs/core/oscquery/server.h>
#include <pxs/core/physics/physics.h>
#include <pxs/core/timecode/clock.h>
#include <pxs/core/timecode/router.h>
#include <pxs/core/timecode/timecode.h>
#include <pxs/core/timeline/timeline.h>
#include <pxs/core/tree/bind.h>
#include <pxs/core/tree/model.h>
#include <pxs/core/tree/osc_bridge.h>
#include <pxs/core/tree/parameter.h>
#include <pxs/core/tree/preset.h>
#include <pxs/core/tree/preset_library.h>
#include <pxs/core/value.h>
#include <pxs/core/version.h>
#include <pxs/core/websocket/frame.h>
#include <pxs/ui/choices.h>
#include <pxs/ui/color.h>
#include <pxs/ui/controls.h>
#include <pxs/ui/draw.h>
#include <pxs/ui/geometry.h>
#include <pxs/ui/multi.h>
#include <pxs/ui/surface.h>
#include <pxs/ui/theme.h>
#include <pxs/ui/values.h>

#include "check.h"

#if defined(QT_VERSION) || defined(QT_CORE_LIB)
#error "pxs-core headers must not include Qt"
#endif

int main()
{
    CHECK(std::string(PXS_CORE_VERSION_STRING).size() > 0);
    return pxs_test::finish("public_headers");
}
