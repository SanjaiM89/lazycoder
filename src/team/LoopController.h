#pragma once
#include <QString>
namespace lazycoder {
namespace team {
enum class LoopState { Idle, Planning, Running, Evaluating, Success, Stalled, Stopped };
inline QString loopStateName(LoopState s) {
    switch(s) {
        case LoopState::Idle: return "Idle";
        case LoopState::Planning: return "Planning";
        case LoopState::Running: return "Running";
        case LoopState::Evaluating: return "Evaluating";
        case LoopState::Success: return "Success";
        case LoopState::Stalled: return "Stalled";
        case LoopState::Stopped: return "Stopped";
    }
    return "Idle";
}
inline bool isTerminal(LoopState s) {
    return s == LoopState::Success || s == LoopState::Stalled || s == LoopState::Stopped;
}
} // namespace team
} // namespace lazycoder
