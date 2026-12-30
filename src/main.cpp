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
}

class $modify(GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto play = PlayLayer::get();
        auto player = m_player1;

        // practice only, so nothing counts as a completion for any spaceuks
            if (play == static_cast<GJBaseGameLayer*>(this) && play->m_isPracticeMode && player && !player->m_isDead) {
            if (zero::tick % 120 == 0) {
                log::info("x={} y={} vy={} ship={} flipped={}",
                    player->getPositionX(), player->getPositionY(),
                    player->m_yVelocity, player->m_isShip, player->m_isUpsideDown);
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
