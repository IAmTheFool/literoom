// undo_history.hpp - UndoHistory<T>: a linear undo / redo history of whole states of one type.
// It knows nothing about what a state is: no edits, no coalescing rules, no labels
// computed from a diff, no UI. AdjustmentSet keeps its edit values in one of these
// (UndoHistory<SidecarEdits>) and decides WHEN to push a step or fold a drag into
// the current one; this class only keeps the list, the position in it, and the cap.
//
// Step 0 is the baseline (what undo can never go behind). At most `maxUndoSteps`
// steps can be undone, so the history holds that many plus the baseline; pushing
// past the cap forgets the oldest steps (the baseline included: the oldest one
// that is kept becomes step 0).
#pragma once
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

template <class T>
class UndoHistory
{
public:
  struct Step
  {
    T state;
    // Non-empty only for a step that names itself (a preset, a LUT choice...).
    // Every other step is described by whoever reads the history, by diffing
    // its state against the one before.
    std::string label;
  };

  explicit UndoHistory(size_t maxUndoSteps, T baseline = T{}) : max_(maxUndoSteps)
  {
    steps_.push_back(Step{std::move(baseline), std::string()});
  }

  // Forgets everything: `baseline` is the one and only step.
  void reset(T baseline)
  {
    steps_.clear();
    steps_.push_back(Step{std::move(baseline), std::string()});
    index_ = 0;
  }

  // Adds `state` after the current step as the new current step. Any redo tail is
  // dropped first; the oldest steps beyond the cap are forgotten after.
  void push(T state, std::string label = std::string())
  {
    steps_.erase(steps_.begin() + static_cast<std::ptrdiff_t>(index_) + 1, steps_.end());
    steps_.push_back(Step{std::move(state), std::move(label)});
    ++index_;
    if (steps_.size() > max_ + 1)
    {
      const size_t drop = steps_.size() - (max_ + 1);
      steps_.erase(steps_.begin(), steps_.begin() + static_cast<std::ptrdiff_t>(drop));
      index_ -= drop;
    }
  }

  // Overwrites the current step with `state` (and gives it no label of its own):
  // how a drag of one control stays one step instead of one per frame.
  void replaceCurrent(T state) { steps_[index_] = Step{std::move(state), std::string()}; }

  bool canUndo() const { return index_ > 0; }
  bool canRedo() const { return index_ + 1 < steps_.size(); }
  // True when there is nothing to redo: the current step is the newest.
  bool atNewest() const { return index_ + 1 == steps_.size(); }

  // Each moves the position and says whether it did; read the new current state with current().
  bool stepBack()
  {
    if (!canUndo())
      return false;
    --index_;
    return true;
  }
  bool stepForward()
  {
    if (!canRedo())
      return false;
    ++index_;
    return true;
  }
  // Jumps to step `i` (false, and no move, if there is no such step or it is the current one).
  bool goTo(size_t i)
  {
    if (i >= steps_.size() || i == index_)
      return false;
    index_ = i;
    return true;
  }

  const T &current() const { return steps_[index_].state; }
  const T &newest() const { return steps_.back().state; }
  size_t size() const { return steps_.size(); }
  size_t index() const { return index_; }
  const Step &step(size_t i) const { return steps_[i]; }

private:
  size_t max_;
  std::vector<Step> steps_;
  size_t index_ = 0;
};
