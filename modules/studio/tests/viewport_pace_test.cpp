// How the edited game's viewport keeps up: each iteration's time, and each
// flight timed from the input read to the frame that shows it, submitted
// and found done.

#include "../src/viewport_pace.h"
#include "rawframe/test/test.h"

using namespace rawframe;

namespace {

execution::MonotonicInstant atUs(std::int64_t microseconds) {
    return execution::MonotonicInstant{microseconds * 1000};
}

render::FramePace paced(std::uint64_t submitted, std::int64_t submittedUs, std::uint64_t done, std::int64_t doneUs) {
    return render::FramePace{
        .done = done, .submitted = submitted, .submittedAt = atUs(submittedUs), .doneAt = atUs(doneUs)};
}

} // namespace

RAWFRAME_TEST(AFlightIsTimedToTheFrameSubmittedAfterItAndItsEnd) {
    studio::ViewportPace pace;
    // Frame 1 was submitted before the input: it does not show it.
    pace.moved(atUs(1000));
    pace.moved(atUs(1500));
    pace.ended(atUs(900), atUs(1100), paced(1, 950, 0, 0));
    // Frame 2, submitted after it, shows it; it is found done later.
    pace.ended(atUs(9000), atUs(12000), paced(2, 11000, 1, 10000));
    pace.ended(atUs(17000), atUs(18000), paced(2, 11000, 2, 17500));
    const studio::ViewportPaceSummary kSeen = pace.summary();
    RAWFRAME_EXPECT(kSeen.iterations == 3);
    RAWFRAME_EXPECT(kSeen.flights == 1);
    // From the first input of the flight, not the later one in it.
    RAWFRAME_EXPECT(kSeen.submittedMedianUs == 10000);
    RAWFRAME_EXPECT(kSeen.doneMedianUs == 16500 && kSeen.doneMostUs == 16500);
}

RAWFRAME_TEST(AFlightIsDoneNoLaterThanAFrameAfterItFoundDone) {
    studio::ViewportPace pace;
    pace.moved(atUs(1000));
    pace.ended(atUs(900), atUs(3000), paced(1, 2000, 0, 0));
    // Frame 2 submitted before frame 1 was seen done; frame 2 found done,
    // so frame 1 was done by then.
    pace.ended(atUs(9000), atUs(12000), paced(2, 11000, 0, 0));
    pace.ended(atUs(17000), atUs(19000), paced(2, 11000, 2, 18000));
    // The next flight is timed afresh.
    pace.moved(atUs(20000));
    pace.ended(atUs(19000), atUs(22000), paced(3, 21000, 3, 21500));
    const studio::ViewportPaceSummary kSeen = pace.summary();
    RAWFRAME_EXPECT(kSeen.flights == 2 && kSeen.submittedMedianUs == 1000);
    RAWFRAME_EXPECT(kSeen.doneMedianUs == 17000 && kSeen.doneMostUs == 17000 && kSeen.doneP95Us == 17000);
}

RAWFRAME_TEST(AnIterationsTimeIsFromItsStartToItsEnd) {
    studio::ViewportPace pace;
    for (std::int64_t each = 1; each <= 100; ++each) {
        pace.ended(atUs(each * 10000), atUs((each * 10000) + each), {});
    }
    const studio::ViewportPaceSummary kSeen = pace.summary();
    RAWFRAME_EXPECT(kSeen.iterations == 100 && kSeen.flights == 0);
    RAWFRAME_EXPECT(kSeen.iterationMedianUs == 51 && kSeen.iterationP95Us == 96);
    RAWFRAME_EXPECT(kSeen.doneMedianUs == 0);
}
