#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <memory>

#include "agent.hpp"

using namespace geode::prelude;

namespace zero {
    std::unique_ptr<Agent> agent;
    std::filesystem::path file;
    bool holding = false;
    int tick = 0;
    float lastX = 0.f, direction = 1.f, bestPercent = 0.f;

    Mode modeOf(PlayerObject* p) {
        if (p->m_isShip) return SHIP;
        if (p->m_isBall) return BALL;
        if (p->m_isBird) return UFO;
        if (p->m_isDart) return WAVE;
        if (p->m_isRobot) return ROBOT;
        if (p->m_isSpider) return SPIDER;
        if (p->m_isSwing) return SWING;
        return CUBE;
    }

    bool isOrb(GameObjectType t) {
        return t == GameObjectType::YellowJumpRing || t == GameObjectType::PinkJumpRing
            || t == GameObjectType::RedJumpRing || t == GameObjectType::GravityRing
            || t == GameObjectType::GreenRing || t == GameObjectType::DashRing
            || t == GameObjectType::GravityDashRing || t == GameObjectType::DropRing
            || t == GameObjectType::CustomRing || t == GameObjectType::SpiderOrb
            || t == GameObjectType::TeleportOrb;
    }

    struct Near { float x = 450.f, low = 0.f, high = 0.f; };

    struct View {
        State state;
        bool orbClose = false;
    };

    View look(CCArray* objects, PlayerObject* p, PlayerObject* second) {
        View view;
        std::array<char, GRID> grid{};
        CCPoint from = p->getPosition();
        float up = p->m_isUpsideDown ? -1.f : 1.f;
        Near hazard, hazard2, solid, orb;
        float floorGap = 135.f, ceilingGap = 135.f, otherHazard = 450.f;

        for (auto object : CCArrayExt<GameObject*>(objects)) {
            auto type = object->m_objectType;
            if (type == GameObjectType::Decoration || object->m_isTrigger || object->m_isGroupDisabled) continue;

            float rough = object->getPositionX() - from.x;
            if (rough < -600.f || rough > 600.f) continue;

            CCRect box = object->getObjectRect();
            // x counts forwards in the direction of travel, y is "up" for the current gravity
            float left = box.getMinX() - from.x, right = box.getMaxX() - from.x;
            if (direction < 0.f) { std::swap(left, right); left = -left; right = -right; }
            float low = (box.getMinY() - from.y) * up, high = (box.getMaxY() - from.y) * up;
            if (low > high) std::swap(low, high);

            int kind = 3;
            if (type == GameObjectType::Solid || type == GameObjectType::Slope) kind = 0;
            else if (type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard) kind = 1;
            else if (isOrb(type)) kind = 2;

            if (kind == 2 && right > -30.f && left < 60.f && high > -90.f && low < 90.f) view.orbClose = true;

            if (kind == 0 && left < 15.f && right > -15.f) {
                if (high <= 0.f) floorGap = std::min(floorGap, -high);
                if (low >= 0.f) ceilingGap = std::min(ceilingGap, low);
            }

            if (second && kind == 1) {
                float dy = object->getPositionY() - second->getPositionY();
                if (rough * direction > -15.f && std::abs(dy) < 60.f) otherHazard = std::min(otherHazard, rough * direction);
            }

            if (right > -15.f && high > -135.f && low < 135.f) {
                Near found{std::max(0.f, left), low, high};
                if (kind == 1 && found.x < hazard.x) { hazard2 = hazard; hazard = found; }
                else if (kind == 1 && found.x < hazard2.x) hazard2 = found;
                else if (kind == 0 && high > -14.f && found.x < solid.x) solid = found;
                else if (kind == 2 && found.x < orb.x) orb = found;
            }

            for (int c = 0; c < COLS; c++) {
                float cell = -30.f + c * 30.f;
                if (right <= cell || left >= cell + 30.f) continue;
                for (int r = 0; r < ROWS; r++) {
                    float bottom = -135.f + r * 30.f;
                    if (high <= bottom || low >= bottom + 30.f) continue;
                    grid[(c * ROWS + r) * KINDS + kind] = 1;
                }
            }
        }

        State& s = view.state;
        s.mode = modeOf(p);
        for (int i = 0; i < GRID; i++) if (grid[i]) s.set(i, 1.f);

        int i = GRID;
        s.set(i++, static_cast<float>(p->m_yVelocity) * up / 15.f);
        s.set(i++, p->m_isOnGround ? 1.f : 0.f);
        s.set(i++, holding ? 1.f : 0.f);
        s.set(i++, static_cast<float>(p->m_playerSpeed));
        s.set(i++, from.y / 600.f);
        s.set(i++, p->m_isUpsideDown ? 1.f : 0.f);
        s.set(i++, p->m_vehicleSize < 1.f ? 1.f : 0.f);
        s.set(i++, direction < 0.f ? 1.f : 0.f);
        s.set(i++, floorGap / 135.f);
        s.set(i++, ceilingGap / 135.f);
        for (auto const& n : {hazard, hazard2, solid, orb}) {
            bool seen = n.x < 450.f;
            s.set(i++, seen ? 1.f - n.x / 450.f : 0.f);
            s.set(i++, seen ? n.low / 135.f : 0.f);
            s.set(i++, seen ? n.high / 135.f : 0.f);
        }
        if (second) {
            s.set(i, 1.f);
            s.set(i + 1, (second->getPositionY() - from.y) / 300.f);
            s.set(i + 2, static_cast<float>(second->m_yVelocity) / 15.f);
            s.set(i + 3, second->m_isOnGround ? 1.f : 0.f);
            s.set(i + 4, 1.f - otherHazard / 450.f);
        }

        float place = std::clamp(from.x / 30.f, 0.f, PLACES - 2.f);
        int slot = static_cast<int>(place);
        float part = place - slot;
        s.set(GRID + EXTRA + slot, 1.f - part);
        s.set(GRID + EXTRA + slot + 1, part);
        return view;
    }

    void button(GJBaseGameLayer* layer, bool down) {
        holding = down;
        layer->handleButton(down, 1, true);
    }
}

class $modify(GJBaseGameLayer) {
    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto play = PlayLayer::get();
        auto player = m_player1;

        // practice only, so nothing counts as a completion for spaceuks
        if (zero::agent && play == static_cast<GJBaseGameLayer*>(this) && play->m_isPracticeMode
            && player && !player->m_isDead) {
            if (zero::tick % 4 == 0) {
                float x = player->getPositionX();
                if (std::abs(x - zero::lastX) > 0.5f) zero::direction = x > zero::lastX ? 1.f : -1.f;
                zero::lastX = x;

                auto view = zero::look(m_objects, player, m_gameState.m_isDualMode ? m_player2 : nullptr);
                auto mode = static_cast<zero::Mode>(view.state.mode);

                bool flying = mode == zero::SHIP || mode == zero::UFO || mode == zero::WAVE || mode == zero::SWING;
                // the robot's jump height depends on how long the button stays down
                bool canAct = flying || player->m_isOnGround || view.orbClose
                    || (mode == zero::ROBOT && zero::holding);
                // in these modes what matters is the click itself, not holding
                bool clicks = mode == zero::BALL || mode == zero::UFO || mode == zero::SPIDER
                    || mode == zero::SWING || view.orbClose;

                bool press = false;
                if (canAct) {
                    float pressChance = clicks ? 0.2f : 0.5f;
                    press = zero::agent->act(view.state, zero::agent->exploration(x), pressChance) == 1;
                }

                if (press && zero::holding && clicks) zero::button(this, false);
                if (press != zero::holding) zero::button(this, press);
            }
            zero::tick++;
        }

        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(ZeroPlayLayer, PlayLayer) {
    struct Fields {
        CCLabelBMFont* label = nullptr;
    };

    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
        zero::agent.reset();
        if (!PlayLayer::init(level, useReplay, dontCreateObjects)) return false;

        // one brain per level. Geode's path type doesn't convert by itself, hence the string
        auto name = fmt::format("brain3_{}.bin", level->m_levelID.value());
        auto text = (Mod::get()->getSaveDir() / name.c_str()).string();
        zero::file = std::filesystem::path(std::u8string(text.begin(), text.end()));
        zero::agent = std::make_unique<zero::Agent>();
        zero::agent->load(zero::file);
        zero::bestPercent = 0.f;

        auto label = CCLabelBMFont::create("AI: turn on practice mode", "bigFont.fnt");
        label->setScale(0.35f);
        label->setAnchorPoint({0.f, 0.f});
        label->setPosition({8.f, 8.f});
        label->setOpacity(180);
        this->addChild(label, 1000);
        m_fields->label = label;
        return true;
    }

    void status() {
        if (!zero::agent || !m_fields->label) return;
        auto text = fmt::format("AI attempt {}  best this session {:.1f}%",
            zero::agent->episodes + 1, zero::bestPercent);
        m_fields->label->setString(text.c_str());
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);

        // the anticheat spike calls this too
        if (!zero::agent || object == m_anticheatSpike || !m_isPracticeMode || !player->m_isDead) return;
        if (!zero::agent->died(player->getPositionX())) return;

        float percent = this->getCurrentPercent();
        zero::bestPercent = std::max(zero::bestPercent, percent);
        log::info("attempt {}: {:.2f}% (best this session {:.2f}%)", zero::agent->episodes, percent, zero::bestPercent);
        if (zero::agent->episodes % 25 == 0) zero::agent->save(zero::file);
    }

    void levelComplete() {
        if (zero::agent && m_isPracticeMode) {
            zero::agent->completed();
            zero::agent->save(zero::file);
            log::info("level completed on attempt {}", zero::agent->episodes);
        }
        PlayLayer::levelComplete();
    }

    void resetLevel() {
        zero::holding = false;
        zero::tick = 0;
        zero::direction = 1.f;
        zero::lastX = 0.f;
        if (zero::agent) zero::agent->forget();
        PlayLayer::resetLevel();
        this->status();
    }

    void onQuit() {
        if (zero::agent) zero::agent->save(zero::file);
        zero::agent.reset();
        PlayLayer::onQuit();
    }
};
