// Look-ahead simulation.
//
// The buffer needs to know whether an input made right now would crash you a
// few frames later, and whether the same input made a little later would not.
// To find out, it copies the player's physics state onto an invisible second
// PlayerObject and steps that copy forward with the game's own movement and
// collision code. Anything the copy touches that could change the real game
// (triggers, orbs, portals, pads, coins, checkpoints...) is blocked in
// SimGuards.cpp, and touching an orb/pad/portal marks the run "uncertain" so the
// buffer leaves that input alone.

#include "Shared.hpp"

namespace fb::sim {

namespace {
    PlayLayer* s_owner = nullptr;          // layer the copy belongs to
    cocos2d::CCNode* s_holder = nullptr;   // invisible node, child of the layer
    PlayerObject* s_copy = nullptr;        // the simulated player
    bool s_createFailed = false;           // don't retry every frame if creation failed

    bool s_active = false;
    bool s_died = false;
    bool s_uncertain = false;

    struct ActiveScope {
        ActiveScope() {
            s_active = true;
            s_died = false;
            s_uncertain = false;
        }
        ~ActiveScope() { s_active = false; }
        ActiveScope(ActiveScope const&) = delete;
        ActiveScope& operator=(ActiveScope const&) = delete;
    };

    template <class A, class B>
    bool missing(A* real, B* copy) {
        return real != nullptr && copy == nullptr;
    }

    bool hasEntries(cocos2d::CCDictionary* dict) {
        return dict && dict->count() > 0;
    }

    // Whether the player's per-step collision log still holds the previous
    // step's entries (the game clears it once per step).
    bool logHasData(PlayerObject* p) {
        return hasEntries(p->m_collisionLogTop) || hasEntries(p->m_collisionLogBottom) ||
               hasEntries(p->m_collisionLogLeft) || hasEntries(p->m_collisionLogRight) ||
               p->m_lastCollisionBottom != -1 || p->m_lastCollisionTop != -1 ||
               p->m_lastCollisionLeft != -1 || p->m_lastCollisionRight != -1;
    }

    void clearLog(PlayerObject* p) {
        if (p->m_collisionLogTop) p->m_collisionLogTop->removeAllObjects();
        if (p->m_collisionLogBottom) p->m_collisionLogBottom->removeAllObjects();
        if (p->m_collisionLogLeft) p->m_collisionLogLeft->removeAllObjects();
        if (p->m_collisionLogRight) p->m_collisionLogRight->removeAllObjects();
    }

    // Keep the copy's trails and particles hidden and idle.
    void quiet(PlayerObject* c) {
        if (c->m_regularTrail) c->m_regularTrail->setVisible(false);
        if (c->m_shipStreak) c->m_shipStreak->setVisible(false);
        if (c->m_waveTrail) c->m_waveTrail->setVisible(false);
        if (c->m_particleSystems) {
            for (unsigned int i = 0; i < c->m_particleSystems->count(); ++i) {
                if (auto particle = typeinfo_cast<cocos2d::CCParticleSystem*>(c->m_particleSystems->objectAtIndex(i))) {
                    particle->stopSystem();
                    particle->setVisible(false);
                }
            }
        }
    }

    PlayerObject* ensureCopy(PlayLayer* layer) {
        if (s_owner == layer && s_copy) return s_copy;
        if (s_owner != layer) {
            // Old pointers belonged to another layer, which owns (and frees) them.
            s_owner = layer;
            s_holder = nullptr;
            s_copy = nullptr;
            s_createFailed = false;
        }
        if (s_createFailed) return nullptr;

        if (!s_holder) {
            auto holder = cocos2d::CCNode::create();
            holder->setVisible(false);
            holder->setID("simulation"_spr);
            layer->addChild(holder);
            s_holder = holder;
        }

        // The copy's particles and trails get added to this layer, which sits
        // inside the invisible holder, so nothing it does is ever drawn.
        auto sink = cocos2d::CCLayer::create();
        sink->setVisible(false);
        s_holder->addChild(sink);

        auto gm = GameManager::get();
        auto copy = PlayerObject::create(gm->getPlayerFrame(), gm->getPlayerShip(), layer, sink, true);
        if (!copy) {
            s_createFailed = true;
            return nullptr;
        }
        copy->setID("simulated-player"_spr);
        sink->addChild(copy);
        copy->setVisible(false);
        quiet(copy);

        s_copy = copy;
        return s_copy;
    }

    // Copy everything that affects movement and collisions from the real player.
    bool sync(PlayerObject* c, PlayerObject* r) {
        // Let the game set up the right vehicle (sprites, robot/spider rigs...)
        // whenever the mode, size or orientation changes.
        if (modeOf(c) != modeOf(r) || c->m_vehicleSize != r->m_vehicleSize ||
            c->m_isPlatformer != r->m_isPlatformer || c->m_isUpsideDown != r->m_isUpsideDown ||
            c->m_isSideways != r->m_isSideways || c->m_isGoingLeft != r->m_isGoingLeft) {
            c->copyAttributes(r);
        }

        // The copy must own every helper object the real player is using in
        // its current mode, or the game's update code could touch a null pointer.
        if (!c->m_collisionLogTop || !c->m_collisionLogBottom || !c->m_collisionLogLeft ||
            !c->m_collisionLogRight || !c->m_touchingRings || !c->m_particleSystems)
            return false;
        if (missing(r->m_regularTrail, c->m_regularTrail) || missing(r->m_shipStreak, c->m_shipStreak) ||
            missing(r->m_waveTrail, c->m_waveTrail) || missing(r->m_vehicleSprite, c->m_vehicleSprite) ||
            missing(r->m_birdVehicle, c->m_birdVehicle) || missing(r->m_iconSprite, c->m_iconSprite) ||
            missing(r->m_mainLayer, c->m_mainLayer) || missing(r->m_actionManager, c->m_actionManager))
            return false;
        if (r->m_isRobot && (missing(r->m_robotSprite, c->m_robotSprite) ||
                             missing(r->m_robotBatchNode, c->m_robotBatchNode) ||
                             missing(r->m_robotFire, c->m_robotFire)))
            return false;
        if (r->m_isSpider && (missing(r->m_spiderSprite, c->m_spiderSprite) ||
                              missing(r->m_spiderBatchNode, c->m_spiderBatchNode)))
            return false;
        if (r->m_isSwing && (missing(r->m_swingFireMiddle, c->m_swingFireMiddle) ||
                             missing(r->m_swingFireBottom, c->m_swingFireBottom) ||
                             missing(r->m_swingFireTop, c->m_swingFireTop)))
            return false;

        // Node transform. The base implementations are used on purpose:
        // PlayerObject's own setters also move sprites and effects around.
        c->cocos2d::CCNode::setPosition(r->getPosition());
        c->cocos2d::CCNode::setRotationX(r->getRotationX());
        c->cocos2d::CCNode::setRotationY(r->getRotationY());
        c->cocos2d::CCNode::setScaleX(r->getScaleX());
        c->cocos2d::CCNode::setScaleY(r->getScaleY());
        c->cocos2d::CCNode::setContentSize(r->getContentSize());

        // GameObject state used for movement and hitboxes.
        c->m_positionX = r->m_positionX;
        c->m_positionY = r->m_positionY;
        c->m_lastPosition = r->m_lastPosition;
        c->m_unmodifiedPositionX = r->m_unmodifiedPositionX;
        c->m_unmodifiedPositionY = r->m_unmodifiedPositionY;
        c->m_startPosition = r->m_startPosition;
        c->m_width = r->m_width;
        c->m_height = r->m_height;
        c->m_scaleX = r->m_scaleX;
        c->m_scaleY = r->m_scaleY;
        c->m_isFlipX = r->m_isFlipX;
        c->m_isFlipY = r->m_isFlipY;
        c->m_customBoxOffset = r->m_customBoxOffset;
        c->m_boxOffset = r->m_boxOffset;
        c->m_boxOffsetCalculated = r->m_boxOffsetCalculated;
        c->m_objectRadius = r->m_objectRadius;
        c->m_objectRect = r->m_objectRect;
        c->m_isObjectRectDirty = r->m_isObjectRectDirty;
        c->m_isOrientedBoxDirty = true;

        // PlayerObject state (generated list).
#define COPY(field) c->field = r->field
#include "CopyFields.inl"
#undef COPY

        // Things the copy must never do or carry over.
        c->m_playEffects = false;
        c->m_isDead = false;
        c->m_pendingCheckpoint = nullptr;
        c->m_quickCheckpointMode = false;
        c->m_shouldTryPlacingCheckpoint = false;
        c->m_checkpointTimeout = false;
        c->m_canPlaceCheckpoint = false;
        c->m_touchingRings->removeAllObjects();
        clearLog(c);
        c->stopAllActions();
        return true;
    }
}

bool active() { return s_active; }
PlayerObject* copy() { return s_copy; }
void onCopyDied() { s_died = true; }
void markUncertain() { s_uncertain = true; }

void forget() {
    s_owner = nullptr;
    s_holder = nullptr;
    s_copy = nullptr;
    s_createFailed = false;
    s_active = false;
}

bool supported(PlayLayer* layer, PlayerObject* real) {
    if (!layer || !real) return false;
    if (real->m_isDead || real->m_isDashing || real->m_isLocked) return false;
    if (layer->m_playerDied || layer->m_hasCompletedLevel || layer->m_levelEndAnimationStarted) return false;
    return true;
}

SimResult run(PlayLayer* layer, PlayerObject* real, std::vector<SimEvent> const& events,
              int horizon, StepTiming const& timing, int& budget) {
    SimResult result;
    if (s_active || horizon <= 0) {
        result.uncertain = true;
        return result;
    }

    auto c = ensureCopy(layer);
    if (!c) {
        result.uncertain = true;
        return result;
    }

    bool resetFirst = logHasData(real);

    ActiveScope scope;
    if (!sync(c, real)) {
        result.uncertain = true;
        return result;
    }
    // Setting the copy up is not part of the simulation.
    s_died = false;
    s_uncertain = false;

    size_t next = 0;
    for (int step = 0; step < horizon; ++step) {
        if (budget-- <= 0) {
            result.uncertain = true;
            break;
        }

        while (next < events.size() && events[next].tick <= step) {
            if (events[next].tick == step) {
                if (events[next].push) c->pushButton(PlayerButton::Jump);
                else c->releaseButton(PlayerButton::Jump);
            }
            ++next;
        }

        if (step > 0 || resetFirst) c->resetCollisionLog(false);
        c->update(timing.update);
        if (!s_died && !c->m_isDead) {
            layer->checkCollisions(c, timing.collision, timing.collisionFlag);
        }
        if (!s_died && !c->m_isDead && !timing.rotationInsideUpdate) {
            c->updateRotation(timing.rotation);
        }

        if (s_uncertain) {
            result.uncertain = true;
            break;
        }
        if (s_died || c->m_isDead) {
            result.deathTick = step;
            break;
        }
        if (step == horizon - 1) result.survived = true;
    }

    quiet(c);
    return result;
}

bool predictStep(PlayLayer* layer, PlayerObject* real, StepTiming const& timing,
                 cocos2d::CCPoint& outPos, double& outYVelocity, bool& outDied) {
    int budget = 1;
    auto result = run(layer, real, {}, 1, timing, budget);
    if (result.uncertain || !s_copy) return false;
    outPos = s_copy->getPosition();
    outYVelocity = s_copy->m_yVelocity;
    outDied = !result.survived;
    return true;
}

} // namespace fb::sim
