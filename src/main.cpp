#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include "agent.hpp"

using namespace geode::prelude;

namespace zero {
    bool holding = false;
    int tick = 0;
    float best = 0.f;
    bool loaded = false;

    // Geode's path type doesn't convert to std::filesystem::path by itself
    std::filesystem::path brainFile() {
        auto text = (Mod::get()->getSaveDir() / "brain.bin").string();
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    Agent& agent() {
        static Agent a;
        if (!loaded) {
            loaded = true;
            a.load(brainFile());
        }
        return a;
    }

    // a grid around the player: solids, hazards and other things (orbs, pads, portals)
    State look(CCArray* objects, PlayerObject* p) {
        State s(INPUTS, 0.f);
        CCPoint from = p->getPosition();
        float up = p->m_isUpsideDown ? -1.f : 1.f;

        for (auto object : CCArrayExt<GameObject*>(objects)) {
            auto type = object->m_objectType;
            if (type == GameObjectType::Decoration) continue;

            float x = object->getPositionX() - from.x;
            if (x < -200.f || x > 600.f) continue;

            CCRect box = object->getObjectRect();
            box.origin = box.origin - from;

            int kind = 2;
            if (type == GameObjectType::Solid || type == GameObjectType::Slope) kind = 0;
            if (type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard) kind = 1;

            float low = box.getMinY() * up, high = box.getMaxY() * up;
            if (low > high) std::swap(low, high);

            for (int c = 0; c < COLS; c++) {
                float left = -30.f + c * 30.f;
                if (box.getMaxX() <= left || box.getMinX() >= left + 30.f) continue;
                for (int r = 0; r < ROWS; r++) {
                    float bottom = -135.f + r * 30.f;
                    if (high <= bottom || low >= bottom + 30.f) continue;
                    s[(c * ROWS + r) * KINDS + kind] = 1.f;
                }
            }
        }

        int i = COLS * ROWS * KINDS;
        s[i++] = static_cast<float>(p->m_yVelocity) * up / 15.f;
        s[i++] = p->m_isOnGround ? 1.f : 0.f;
        s[i++] = holding ? 1.f : 0.f;
        s[i++] = p->m_isShip ? 1.f : 0.f;
        s[i++] = static_cast<float>(p->m_playerSpeed);
        s[i++] = from.y / 600.f;
        return s;
    }
}

class $modify(GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto play = PlayLayer::get();
        auto player = m_player1;

        // practice only, so nothing counts as a completion for spaceuks
        if (play == static_cast<GJBaseGameLayer*>(this) && play->m_isPracticeMode && player && !player->m_isDead) {
            if (zero::tick % 8 == 0) {
                bool press = zero::agent().act(zero::look(m_objects, player)) == 1;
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

        auto& agent = zero::agent();
        int before = agent.episodes;
        agent.died();
        if (agent.episodes == before) return;

        float percent = this->getCurrentPercent();
        zero::best = std::max(zero::best, percent);
        log::info("attempt {}: {:.2f}% (best {:.2f}%)", agent.episodes, percent, zero::best);
        if (agent.episodes % 25 == 0) agent.save(zero::brainFile());
    }

    void resetLevel() {
        zero::holding = false;
        zero::tick = 0;
        zero::agent().forget();
        PlayLayer::resetLevel();
    }
};
