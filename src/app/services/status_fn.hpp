// app/services/status_fn.hpp: the status-line callback the helpers in services/ report through
//
// The helpers in app/services/ (syncBusy, noteLutProblem) have to put a message
// in the status bar, but they must not know UiController: the controllers
// include these headers, so naming UiController here would make the two folders
// include each other. They take a StatusFn instead. UiController::statusSink()
// makes one, and a test can pass a lambda that records the message.
#pragma once

#include <functional> // std::function
#include <string>     // std::string

// Shows `msg` in the status bar; `isError` picks the error colour.
using StatusFn = std::function<void(std::string msg, bool isError)>;
