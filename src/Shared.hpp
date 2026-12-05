#pragma once

#include <Geode/Geode.hpp>

#include <deque>
#include <vector>

using namespace geode::prelude;

namespace fb {

// ---------------------------------------------------------------------------
// Settings (cached, refreshed whenever a setting changes)
// ---------------------------------------------------------------------------

enum class Mode { Cube = 0, Ship, Ball, Ufo, Wave, Robot, Spider, Swing, Count };

struct Settings {
    bool enabled = true;
    int window = 6;
    int lookahead = 24;
    bool autoLookahead = true;
    bool press[static_cast<int>(Mode::Count)] = { true, true, false, true, true, true, false, false };
    bool releaseWave = true;
    bool releaseShip = true;
    bool releaseRobot = false;
    bool platformer = false;
    bool safeMode = true;
    bool statusLabel = false;
    bool debugLog = false;
};

Settings const& settings();
void reloadSettings();

Mode modeOf(PlayerObject* player);
bool isHeld(PlayerObject* player);

// ---------------------------------------------------------------------------
// Look-ahead simulation of one player on an invisible copy
// ---------------------------------------------------------------------------

// How the real game ran the last normal step for a player. The simulation
// replays steps the same way so its predictions line up with the game.
struct StepTiming {
    float update = 0.25f;
    float collision = 0.25f;
    bool collisionFlag = false;
    float rotation = 0.25f;
    bool rotationInsideUpdate = false;
};

struct SimEvent {
    int tick;
    bool push;
};

struct SimResult {
    bool survived = false;   // reached the end of the horizon alive
    int deathTick = 0;       // step index the copy died in (only if !survived && !uncertain)
    bool uncertain = false;  // touched something the simulation can't model, so don't act on it
};

namespace sim {
    bool active();
    PlayerObject* copy();
    void onCopyDied();
    void markUncertain();

    // Forget the copy (called when a level is entered or left).
    void forget();

    // False when the player is in a state the simulation doesn't handle.
    bool supported(PlayLayer* layer, PlayerObject* real);

    // Simulate `horizon` steps from the player's current state, applying `events`
    // (jump button presses/releases) at the start of the given steps.
    // Every simulated step costs 1 from `budget`; running out counts as uncertain.
    SimResult run(PlayLayer* layer, PlayerObject* real, std::vector<SimEvent> const& events,
                  int horizon, StepTiming const& timing, int& budget);

    // One step with no input change, for checking the simulation against the real game.
    bool predictStep(PlayLayer* layer, PlayerObject* real, StepTiming const& timing,
                     cocos2d::CCPoint& outPos, double& outYVelocity, bool& outDied);
}

// ---------------------------------------------------------------------------
// Buffer state shared between hook files
// ---------------------------------------------------------------------------

namespace buffer {
    // Called from the PlayLayer hooks.
    void onLevelEnter(PlayLayer* layer);
    void onLevelExit();
    void onAttemptReset();

    // True if the buffer moved at least one input this attempt.
    bool attemptWasAssisted();

    // The layer the buffer is running in (nullptr when not in a level).
    PlayLayer* activeLayer();
}

} // namespace fb

#define FB_LOG(...)                                                   \
    do {                                                              \
        if (::fb::settings().debugLog) geode::log::info(__VA_ARGS__); \
    } while (0)
