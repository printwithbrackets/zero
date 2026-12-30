#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <random>

using namespace geode::prelude;

namespace zero {
    std::mt19937 rng{std::random_device{}()};
    std::bernoulli_distribution pressChance{0.3};
    bool holding = false;
    int tick = 0;
    int attempt = 0;
    float best = 0.f;

    struct Thing {
        CCRect box;
        int id;
        GameObjectType type;
    };

    // everything except decoration, positioned relative to the player
    std::vector<Thing> look(CCArray* objects, CCPoint from) {
        std::vector<Thing> seen;

        for (auto object : CCArrayExt<GameObject*>(objects)) {
            if (object->m_objectType == GameObjectType::Decoration) continue;

            float dx = object->getPositionX() - from.x;
            if (dx < -60.f || dx > 600.f) continue;

            CCRect box = object->getObjectRect();
            box.origin = box.origin - from;
            seen.push_back({box, object->m_objectID, object->m_objectType});
        }

        std::sort(seen.begin(), seen.end(), [](Thing const& a, Thing const& b) {
            return a.box.origin.x < b.box.origin.x;
        });
        if (seen.size() > 24) seen.resize(24);
        return seen;
    }

    void logPlayer(PlayerObject* p, int number) {
        log::info("p{} y={} vy={} speed={} size={} flipped={} ground={}",
            number, p->getPositionY(), p->m_yVelocity, p->m_playerSpeed,
            p->m_vehicleSize, p->m_isUpsideDown, p->m_isOnGround);
        log::info("p{} ship={} ufo={} ball={} wave={} robot={} spider={} swing={}",
            number, p->m_isShip, p->m_isBird, p->m_isBall, p->m_isDart,
            p->m_isRobot, p->m_isSpider, p->m_isSwing);
    }
}

class $modify(GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto play = PlayLayer::get();
        auto player = m_player1;

        // practice only, so nothing counts as a completion for spaceuks
        if (play == static_cast<GJBaseGameLayer*>(this) && play->m_isPracticeMode && player && !player->m_isDead) {
            if (zero::tick % 120 == 0) {
                zero::logPlayer(player, 1);
                if (m_gameState.m_isDualMode && m_player2) zero::logPlayer(m_player2, 2);

                for (auto const& thing : zero::look(m_objects, player->getPosition())) {
                    log::info("id={} type={} dx={} dy={} w={} h={}",
                        thing.id, static_cast<int>(thing.type),
                        thing.box.origin.x, thing.box.origin.y,
                        thing.box.size.width, thing.box.size.height);
                }
            }

            if (zero::tick % 24 == 0) {
                bool press = zero::pressChance(zero::rng);
                if (press != zero::holding) {
                    zero::holding = press;
                    this->handleButton(press, 1, true);
                }
            }

            zero::tick++;
        }

        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(PlayLayer) {
    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);

        // the anticheat spike calls this too
        if (object == m_anticheatSpike || !m_isPracticeMode || !player->m_isDead) return;

        float percent = this->getCurrentPercent();
        zero::best = std::max(zero::best, percent);
        log::info("attempt {}: {:.2f}% (best {:.2f}%)", ++zero::attempt, percent, zero::best);
    }

    void resetLevel() {
        zero::holding = false;
        zero::tick = 0;
        PlayLayer::resetLevel();
    }
};
