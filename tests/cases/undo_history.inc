// engine/edit/undo_history.hpp: the generic list-with-a-position, tested with plain ints
// (it knows nothing about edits).
#include "engine/edit/undo_history.hpp"

#include <string>

TEST_CASE("undo_history: baselineOnly", "[undo_history]")
{
  UndoHistory<int> h(5, 7);
  CHECK((h.size() == 1 && h.index() == 0 && h.current() == 7 && h.newest() == 7));
  CHECK((!h.canUndo() && !h.canRedo() && h.atNewest()));
  CHECK((!h.stepBack() && !h.stepForward() && !h.goTo(0) && !h.goTo(1)));
  CHECK((h.step(0).state == 7 && h.step(0).label.empty()));
  UndoHistory<int> d(5); // the baseline defaults to T{}
  CHECK(d.current() == 0);
}

TEST_CASE("undo_history: pushAndWalk", "[undo_history]")
{
  UndoHistory<int> h(10);
  h.push(1);
  h.push(2, "two");
  h.push(3);
  CHECK((h.size() == 4 && h.index() == 3 && h.current() == 3 && h.atNewest() && h.canUndo() && !h.canRedo()));
  CHECK((h.step(2).label == "two" && h.step(1).label.empty()));

  CHECK((h.stepBack() && h.current() == 2 && h.index() == 2));
  CHECK((!h.atNewest() && h.canRedo() && h.newest() == 3)); // newest() is the end of the list, not the position
  CHECK((h.stepForward() && h.current() == 3 && h.atNewest()));
  CHECK(!h.stepForward()); // nothing newer

  CHECK((h.goTo(0) && h.current() == 0 && h.index() == 0));
  CHECK(!h.stepBack()); // the baseline is the floor
  CHECK(!h.goTo(0));    // already there: no move reported
  CHECK(!h.goTo(4));    // no such step: nothing changes
  CHECK(h.index() == 0);
  CHECK((h.goTo(3) && h.current() == 3));
}

TEST_CASE("undo_history: pushDropsTheRedoTail", "[undo_history]")
{
  UndoHistory<int> h(10);
  for (int i = 1; i <= 4; ++i)
    h.push(i);
  h.goTo(1);
  h.push(99, "new");
  CHECK((h.size() == 3 && h.index() == 2 && h.current() == 99 && h.newest() == 99));
  CHECK((h.step(0).state == 0 && h.step(1).state == 1 && h.step(2).label == "new"));
  CHECK(!h.canRedo()); // the steps 2..4 are gone
}

TEST_CASE("undo_history: capForgetsTheOldest", "[undo_history]")
{
  UndoHistory<int> h(3); // the baseline plus at most 3 undoable steps
  for (int i = 1; i <= 3; ++i)
    h.push(i);
  CHECK((h.size() == 4 && h.index() == 3 && h.step(0).state == 0));
  h.push(4);
  CHECK((h.size() == 4 && h.index() == 3 && h.current() == 4));
  CHECK((h.step(0).state == 1 && h.step(3).state == 4)); // step 0 (the old baseline) was dropped
  for (int i = 5; i <= 20; ++i)
    h.push(i);
  CHECK((h.size() == 4 && h.step(0).state == 17 && h.current() == 20));

  // The position follows its step when older ones are forgotten while it is not at the end.
  UndoHistory<int> g(3);
  g.push(1);
  g.push(2);
  g.stepBack(); // at 1, with 2 to redo
  g.push(10);   // drops 2: {0, 1, 10}
  CHECK((g.index() == 2 && g.current() == 10));
  g.push(11);
  g.push(12); // 5 steps would exist: the first one goes
  CHECK((g.size() == 4 && g.index() == 3 && g.current() == 12 && g.step(0).state == 1));
  while (g.stepBack())
  {
  }
  CHECK((g.index() == 0 && g.current() == 1)); // can undo exactly 3 steps, no more
}

TEST_CASE("undo_history: replaceCurrentFoldsADrag", "[undo_history]")
{
  UndoHistory<int> h(10);
  h.push(1, "named");
  h.replaceCurrent(5);
  CHECK((h.size() == 2 && h.current() == 5));
  CHECK(h.step(1).label.empty()); // an overwritten step has no label of its own any more
  h.replaceCurrent(6);
  CHECK((h.size() == 2 && h.current() == 6 && h.step(0).state == 0));
  // It overwrites the step it is on, wherever that is.
  h.push(7);
  h.goTo(1);
  h.replaceCurrent(60);
  CHECK((h.step(1).state == 60 && h.step(2).state == 7 && h.size() == 3));
}

TEST_CASE("undo_history: resetStartsOver", "[undo_history]")
{
  UndoHistory<std::string> h(4);
  h.push("a");
  h.push("b", "label");
  h.reset("fresh");
  CHECK((h.size() == 1 && h.index() == 0 && h.current() == "fresh" && h.newest() == "fresh"));
  CHECK((!h.canUndo() && !h.canRedo() && h.step(0).label.empty()));
  h.push("c");
  CHECK((h.size() == 2 && h.current() == "c")); // and it still caps at the same size
  for (int i = 0; i < 10; ++i)
    h.push("x");
  CHECK(h.size() == 5);
}
