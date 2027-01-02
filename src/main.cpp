#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <map>
#include <memory>

#include "agent.hpp"

using namespace geode::prelude;

namespace zero {
    std::unique_ptr<Agent> agent;
    std::filesystem::path file;
    bool holding = false;
    // set when you have been playing, so your moves and deaths are never learned from
    bool paused = false;
    CCLabelBMFont* label = nullptr;

    bool flag(char const* name) { return Mod::get()->getSettingValue<bool>(name); }
    float number(char const* name) { return static_cast<float>(Mod::get()->getSettingValue<double>(name)); }
    int whole(char const* name) { return static_cast<int>(Mod::get()->getSettingValue<int64_t>(name)); }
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

    // what it has noticed about its own cube jump, measured from jumps it actually made
    struct Arc { float length = 0.f, height = 0.f; };
    std::map<std::pair<int, bool>, Arc> arcs;   // by speed and mini
    struct Flight { bool active = false, wasGrounded = false; float x = 0.f, y = 0.f, top = 0.f; std::pair<int, bool> key; } flight;

    std::pair<int, bool> arcKey(PlayerObject* p) {
        return {static_cast<int>(p->m_playerSpeed * 100.f), p->m_vehicleSize < 1.f};
    }

    void watchJump(PlayerObject* p) {
        float up = p->m_isUpsideDown ? -1.f : 1.f;
        float x = p->getPositionX(), y = p->getPositionY();
        bool grounded = p->m_isOnGround;

        if (modeOf(p) != CUBE) flight.active = false;
        else if (flight.wasGrounded && !grounded && holding && static_cast<float>(p->m_yVelocity) * up > 0.f) {
            flight = {true, false, x, y, 0.f, arcKey(p)};
        }
        if (flight.active) {
            flight.top = std::max(flight.top, (y - flight.y) * up);
            if (grounded) {
                // only learn from jumps that land at the height they started
                float length = std::abs(x - flight.x);
                if (std::abs(y - flight.y) < 5.f && flight.top > 20.f && length < 450.f) {
                    Arc& arc = arcs[flight.key];
                    bool first = arc.length == 0.f;
                    arc.length = first ? length : arc.length * 0.8f + length * 0.2f;
                    arc.height = first ? flight.top : arc.height * 0.8f + flight.top * 0.2f;
                }
                flight.active = false;
            }
        }
        flight.wasGrounded = grounded;
    }

    // drawn on screen so you can check what it is actually looking at
    CCDrawNode* draw = nullptr;
    std::vector<std::pair<CCRect, int>> seen;

    void showSight(PlayerObject* p, bool jumpHits, bool pressing, float ahead, float rise,
        bool holdHits, bool releaseHits) {
        if (!draw) return;
        draw->clear();
        ccColor4F colors[3] = {{0.2f, 0.6f, 1.f, 1.f}, {1.f, 0.2f, 0.2f, 1.f}, {1.f, 0.9f, 0.1f, 1.f}};
        for (auto const& [box, kind] : seen) {
            CCPoint a{box.getMinX(), box.getMinY()}, b{box.getMaxX(), box.getMinY()},
                c{box.getMaxX(), box.getMaxY()}, d{box.getMinX(), box.getMaxY()};
            draw->drawSegment(a, b, 0.6f, colors[kind]);
            draw->drawSegment(b, c, 0.6f, colors[kind]);
            draw->drawSegment(c, d, 0.6f, colors[kind]);
            draw->drawSegment(d, a, 0.6f, colors[kind]);
        }
        CCPoint from = p->getPosition();
        // white square over the player while it is pressing
        if (pressing) draw->drawDot(from, 5.f, {1.f, 1.f, 1.f, 1.f});
        if (modeOf(p) == WAVE) {
            // the wave moves in straight diagonals: 45 degrees, steeper when mini
            float slope = p->m_vehicleSize < 1.f ? 2.f : 1.f;
            float flip = p->m_isUpsideDown ? -1.f : 1.f;
            for (int side : {1, -1}) {
                bool hits = side > 0 ? holdHits : releaseHits;
                ccColor4F color = hits ? ccColor4F{1.f, 0.1f, 0.1f, 1.f} : ccColor4F{0.2f, 1.f, 0.3f, 1.f};
                draw->drawSegment(from, CCPoint{from.x + direction * 60.f, from.y + flip * side * slope * 60.f}, 0.8f, color);
            }
        }
        if (modeOf(p) != CUBE) return;
        Arc arc = arcs[arcKey(p)];
        if (arc.length <= 0.f) return;
        float up = p->m_isUpsideDown ? -1.f : 1.f;
        ccColor4F color = jumpHits ? ccColor4F{1.f, 0.1f, 0.1f, 1.f} : ccColor4F{0.2f, 1.f, 0.3f, 1.f};
        // while holding in mid-air, this is the next jump, starting where it will land
        from = CCPoint{from.x + direction * ahead, from.y + up * rise};
        CCPoint last = from;
        for (int n = 1; n <= 12; n++) {
            float t = n / 12.f;
            CCPoint next{from.x + direction * arc.length * t, from.y + up * 4.f * arc.height * t * (1.f - t)};
            draw->drawSegment(last, next, 0.8f, color);
            last = next;
        }
    }

    struct View {
        State state;
        bool orbClose = false;
        bool jumpHits = false;
        float ahead = 0.f, rise = 0.f;   // where the jump being judged would start
        bool holdHits = false, releaseHits = false;   // wave paths
    };

    View look(CCArray* objects, PlayerObject* p, PlayerObject* second) {
        View view;
        std::array<char, GRID> grid{};
        seen.clear();
        CCPoint from = p->getPosition();
        float up = p->m_isUpsideDown ? -1.f : 1.f;
        Near hazard, hazard2, solid, orb;
        Arc arc = modeOf(p) == CUBE ? arcs[arcKey(p)] : Arc{};
        float half = p->m_vehicleSize < 1.f ? 9.f : 15.f;
        bool runHits = false, jumpHits = false, landHits = false;
        if (holding && flight.active && !p->m_isOnGround && arc.length > 0.f) {
            view.ahead = std::max(0.f, arc.length - std::abs(from.x - flight.x));
            view.rise = (flight.y - from.y) * up;
        }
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

            if (kind == 1 && arc.length > 0.f) {
                auto touches = [&](float height) { return low < height + half && high > height - half; };
                if (right > -half && left < 60.f + half && touches(0.f)) runHits = true;
                // would a jump started now pass through this hazard?
                float from_ = std::max(0.f, left - view.ahead - half), to = std::min(arc.length, right - view.ahead + half);
                for (int n = 0; from_ <= to && n <= 4; n++) {
                    float t = (from_ + (to - from_) * n / 4.f) / arc.length;
                    if (touches(view.rise + 4.f * arc.height * t * (1.f - t))) jumpHits = true;
                }
                if (left - half < arc.length + 30.f && right + half > arc.length && touches(0.f)) landHits = true;
            }

            bool slopeBlock = type == GameObjectType::Slope;   // its box is too rough to judge
            if (modeOf(p) == WAVE && (kind == 1 || (kind == 0 && !slopeBlock))) {
                float size = p->m_vehicleSize < 1.f ? 3.f : 5.f;
                float slope = p->m_vehicleSize < 1.f ? 2.f : 1.f;
                float start = std::max(0.f, left - size), end = std::min(60.f, right + size);
                if (start <= end) {
                    if (low - size < slope * end && high + size > slope * start) view.holdHits = true;
                    if (low - size < -slope * start && high + size > -slope * end) view.releaseHits = true;
                }
            }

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

            if (kind < 3 && right > -30.f && left < 450.f && high > -135.f && low < 135.f) seen.push_back({box, kind});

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
        if (s.mode == WAVE) {
            s.set(GRID + 28, view.releaseHits ? 1.f : 0.f);
            s.set(GRID + 29, view.holdHits ? 1.f : 0.f);
        }
        if (second) {
            s.set(i, 1.f);
            s.set(i + 1, (second->getPositionY() - from.y) / 300.f);
            s.set(i + 2, static_cast<float>(second->m_yVelocity) / 15.f);
            s.set(i + 3, second->m_isOnGround ? 1.f : 0.f);
            s.set(i + 4, 1.f - otherHazard / 450.f);
        }

        if (arc.length > 0.f) {
            s.set(GRID + 27, 1.f);
            s.set(GRID + 28, runHits ? 1.f : 0.f);
            s.set(GRID + 29, jumpHits ? 1.f : 0.f);
            s.set(GRID + 30, landHits ? 1.f : 0.f);
            // distance to the next spike, measured in jump lengths
            s.set(GRID + 31, hazard.x < 450.f ? std::max(0.f, 1.5f - hazard.x / arc.length) : 0.f);
        }

        view.jumpHits = jumpHits;
        float place = std::clamp(from.x / 30.f, 0.f, PLACES - 2.f);
        int slot = static_cast<int>(place);
        float part = place - slot;
        s.set(GRID + EXTRA + slot, 1.f - part);
        s.set(GRID + EXTRA + slot + 1, part);
        return view;
    }

    // identifies "the same moment" across attempts
    std::uint64_t spotOf(PlayerObject* p) {
        auto part = [](float v, int bits) {
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v))) & ((1ull << bits) - 1);
        };
        std::uint64_t key = part(p->getPositionX() / 4.f, 24);
        key = key << 16 | part(p->getPositionY() / 4.f, 16);
        key = key << 8 | part(static_cast<float>(p->m_yVelocity) * 2.f, 8);
        key = key << 3 | static_cast<std::uint64_t>(modeOf(p));
        key = key << 1 | (p->m_isUpsideDown ? 1u : 0u);
        key = key << 1 | (p->m_vehicleSize < 1.f ? 1u : 0u);
        key = key << 1 | (holding ? 1u : 0u);
        return key;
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
            bool enabled = zero::flag("enabled");
            if (zero::label) zero::label->setVisible(enabled && zero::flag("show-counter"));
            if (!enabled) {
                // let go once, then keep out of the way
                if (zero::holding) zero::button(this, false);
                if (!zero::paused) {
                    zero::paused = true;
                    zero::agent->forget();
                    if (zero::draw) zero::draw->clear();
                }
            }
            // after switching back on, wait for the next respawn
            if (!zero::paused) zero::watchJump(player);
            if (!zero::paused && zero::tick % zero::whole("reaction-ticks") == 0) {
                float x = player->getPositionX();
                if (std::abs(x - zero::lastX) > 0.5f) zero::direction = x > zero::lastX ? 1.f : -1.f;
                zero::lastX = x;

                auto view = zero::look(m_objects, player, m_gameState.m_isDualMode ? m_player2 : nullptr);
                auto mode = static_cast<zero::Mode>(view.state.mode);

                bool flying = mode == zero::SHIP || mode == zero::UFO || mode == zero::WAVE || mode == zero::SWING;
                // the robot's jump height depends on how long the button stays down
                bool canAct = flying || player->m_isOnGround || view.orbClose
                    || ((mode == zero::ROBOT || mode == zero::CUBE) && zero::holding);
                // in these modes what matters is the click itself, not holding
                bool clicks = mode == zero::BALL || mode == zero::UFO || mode == zero::SPIDER
                    || mode == zero::SWING || view.orbClose;

                bool press = false;
                if (canAct) {
                    float pressChance = zero::number("press-chance") * (clicks ? 0.5f : 1.f);
                    float explore = zero::agent->exploration(x, zero::number("safe-randomness"),
                        zero::number("frontier-randomness"), zero::number("frontier-start"));
                    zero::agent->useMemory = zero::flag("death-memory");
                    zero::agent->training = zero::whole("training");
                    // -1 means the network chooses
                    int force = -1;
                    if (zero::flag("no-red-jumps")) {
                        if (mode == zero::CUBE && view.jumpHits && !view.orbClose) force = 0;
                        // wave: if exactly one path crashes, take the other
                        if (mode == zero::WAVE && view.holdHits != view.releaseHits) force = view.holdHits ? 0 : 1;
                    }
                    press = zero::agent->act(view.state, explore, pressChance, zero::spotOf(player), force) == 1;
                }

                if (press && zero::holding && clicks) zero::button(this, false);
                if (press != zero::holding) zero::button(this, press);
                if (zero::flag("show-sight")) zero::showSight(player, view.jumpHits, zero::holding, view.ahead, view.rise,
                    view.holdHits, view.releaseHits);
                else if (zero::draw) zero::draw->clear();
            }
            zero::tick++;
        }

        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};

class $modify(ZeroPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        zero::agent.reset();
        zero::draw = nullptr;
        zero::label = nullptr;
        if (!PlayLayer::init(level, dontCreateObjects)) return false;

        // one brain per level. Geode's path type doesn't convert by itself, hence the string
        auto name = fmt::format("brain5_{}.bin", level->m_levelID.value());
        auto text = (Mod::get()->getSaveDir() / name.c_str()).string();
        zero::file = std::filesystem::path(std::u8string(text.begin(), text.end()));
        zero::agent = std::make_unique<zero::Agent>();
        zero::agent->load(zero::file);
        zero::bestPercent = 0.f;
        zero::arcs.clear();

        auto label = CCLabelBMFont::create("AI: turn on practice mode", "bigFont.fnt");
        label->setScale(0.35f);
        label->setAnchorPoint({0.f, 0.f});
        label->setPosition({8.f, 8.f});
        label->setOpacity(180);
        this->addChild(label, 1000);
        zero::draw = CCDrawNode::create();
        m_objectLayer->addChild(zero::draw, 9999);
        zero::label = label;
        zero::paused = false;
        label->setVisible(zero::flag("enabled") && zero::flag("show-counter"));
        return true;
    }

    void status() {
        if (!zero::agent || !zero::label) return;
        auto text = fmt::format("AI attempt {}  best this session {:.1f}%",
            zero::agent->episodes + 1, zero::bestPercent);
        zero::label->setString(text.c_str());
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);

        // the anticheat spike calls this too
        if (!zero::agent || zero::paused || !zero::flag("enabled") || object == m_anticheatSpike || !m_isPracticeMode || !player->m_isDead) return;
        if (!zero::agent->died(player->getPositionX())) return;

        float percent = this->getCurrentPercent();
        zero::bestPercent = std::max(zero::bestPercent, percent);
        log::info("attempt {}: {:.2f}% (best this session {:.2f}%)", zero::agent->episodes, percent, zero::bestPercent);
        if (zero::agent->episodes % 25 == 0) zero::agent->save(zero::file);
    }

    void levelComplete() {
        if (zero::agent && m_isPracticeMode && !zero::paused && zero::flag("enabled")) {
            zero::agent->completed();
            zero::agent->save(zero::file);
            log::info("level completed on attempt {}", zero::agent->episodes);
        }
        PlayLayer::levelComplete();
    }

    void resetLevel() {
        zero::holding = false;
        zero::paused = !zero::flag("enabled");
        zero::tick = 0;
        zero::direction = 1.f;
        zero::lastX = 0.f;
        zero::flight = {};
        if (zero::agent) zero::agent->forget();
        PlayLayer::resetLevel();
        this->status();
    }

    void onQuit() {
        if (zero::agent) zero::agent->save(zero::file);
        zero::agent.reset();
        zero::draw = nullptr;
        zero::label = nullptr;
        PlayLayer::onQuit();
    }
};

class $modify(ZeroPause, PauseLayer) {
    struct Fields {
        ButtonSprite* toggle = nullptr;
    };

    static char const* toggleText() { return zero::flag("enabled") ? "Zero: ON" : "Zero: OFF"; }

    CCMenuItemSpriteExtra* zeroButton(char const* text, float y, SEL_MenuHandler action, CCMenu* menu) {
        auto sprite = ButtonSprite::create(text);
        sprite->setScale(0.5f);
        auto item = CCMenuItemSpriteExtra::create(sprite, this, action);
        item->setPosition({60.f, y});
        menu->addChild(item);
        return item;
    }

    void customSetup() {
        PauseLayer::customSetup();
        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        this->addChild(menu, 20);

        float middle = CCDirector::get()->getWinSize().height / 2.f;
        auto toggle = this->zeroButton(toggleText(), middle + 35.f, menu_selector(ZeroPause::onZeroToggle), menu);
        m_fields->toggle = static_cast<ButtonSprite*>(toggle->getNormalImage());
        this->zeroButton("Settings", middle, menu_selector(ZeroPause::onZeroSettings), menu);
        this->zeroButton("Reset AI", middle - 35.f, menu_selector(ZeroPause::onZeroReset), menu);
    }

    void onZeroToggle(CCObject*) {
        Mod::get()->setSettingValue<bool>("enabled", !zero::flag("enabled"));
        m_fields->toggle->setString(toggleText());
    }

    void onZeroSettings(CCObject*) {
        openSettingsPopup(Mod::get());
    }

    void onZeroReset(CCObject*) {
        createQuickPopup("Reset AI", "Erase everything Zero learned on this level?", "Cancel", "Reset",
            [](auto, bool yes) {
                if (!yes || !zero::agent) return;
                zero::agent = std::make_unique<zero::Agent>();
                std::error_code error;
                std::filesystem::remove(zero::file, error);
                zero::bestPercent = 0.f;
                zero::arcs.clear();
                // sit out until the next respawn
                zero::paused = true;
            });
    }
};