// What a press does to the entities chosen: a plain press replaces them,
// Shift adds, Control takes away or toggles, and any of them may leave
// nothing chosen.

#include "../src/choosing.h"
#include "rawframe/test/test.h"

using namespace rawframe::studio;

namespace {

using Names = std::vector<std::string>;

} // namespace

RAWFRAME_TEST(APlainPressChoosesWhatItReachedAlone) {
    RAWFRAME_EXPECT(chosenAfter(Names{"a", "b"}, Names{"c", "d"}, Choosing::Replace) == (Names{"c", "d"}));
    // A plain press that reached nothing chooses nothing, as a click on
    // empty space does.
    RAWFRAME_EXPECT(chosenAfter(Names{"a", "b"}, Names{}, Choosing::Replace).empty());
}

RAWFRAME_TEST(ShiftAddsAndControlTakesAway) {
    RAWFRAME_EXPECT(chosenAfter(Names{"a", "b"}, Names{"b", "c"}, Choosing::Add) == (Names{"a", "b", "c"}));
    RAWFRAME_EXPECT(chosenAfter(Names{"a", "b", "c"}, Names{"b", "d"}, Choosing::Subtract) == (Names{"a", "c"}));
    // Taking away every one leaves none.
    RAWFRAME_EXPECT(chosenAfter(Names{"a"}, Names{"a"}, Choosing::Subtract).empty());
}

RAWFRAME_TEST(AToggleTakesAwayTheChosenAndAddsTheRest) {
    RAWFRAME_EXPECT(chosenAfter(Names{"a", "b"}, Names{"b", "c"}, Choosing::Toggle) == (Names{"a", "c"}));
    // A Control-click on the only one chosen leaves none, as in the
    // large editors.
    RAWFRAME_EXPECT(chosenAfter(Names{"a"}, Names{"a"}, Choosing::Toggle).empty());
}

RAWFRAME_TEST(ABoxChoosesByTheKeysItsPressHeld) {
    RAWFRAME_EXPECT(boxChoosing(0) == Choosing::Replace);
    RAWFRAME_EXPECT(boxChoosing(1) == Choosing::Add);
    RAWFRAME_EXPECT(boxChoosing(2) == Choosing::Subtract);
    // Shift first where both are held.
    RAWFRAME_EXPECT(boxChoosing(3) == Choosing::Add);
}

RAWFRAME_TEST(APlainPressHoldsNoKeyWhateverLocksAreOn) {
    // Nothing; Caps Lock, Num Lock, and both.
    RAWFRAME_EXPECT(plainPress(0) && plainPress(16) && plainPress(32) && plainPress(16 | 32));
    // Shift, Control, Alt, Meta; and Shift with Num Lock on.
    RAWFRAME_EXPECT(!plainPress(1) && !plainPress(2) && !plainPress(4) && !plainPress(8) && !plainPress(1 | 32));
    // A box's keys are read through the locks too.
    RAWFRAME_EXPECT(boxChoosing(32) == Choosing::Replace && boxChoosing(1 | 32) == Choosing::Add);
}
