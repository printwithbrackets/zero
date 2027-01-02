#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <algorithm>
#include <fstream>
#include <map>
#include <memory>

#include "agent.hpp"
#include "shape.hpp"

using namespace geode::prelude;

namespace zero {
    std::unique_ptr<Agent> agent;
    std::filesystem::path file;
    bool holding = false;
    // set when you have been playing, so your moves and deaths are never learned from
    bool paused = false;
    // teaching: you play and it watches
    bool teaching = false, userDown = false, userPressed = false, waiting = false;
    State shownState;
    std::uint64_t shownSpot = 0;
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
    std::vector<std::pair<Shape, int>> seen;

    // for the other modes: measure how the path bends, then draw it forwards.
    // "slope" is height gained per unit travelled, with "up" meaning away from gravity
    struct Motion { float lift = 0.f, fall = 0.f, kick = 0.f, limit = 0.f; };
    std::map<std::pair<int, std::pair<int, bool>>, Motion> motions;   // by mode, speed and mini
    struct Last { float x = 0.f, y = 0.f, slope = 0.f; int mode = -1, steps = 0; bool flipped = false, down = false; } last;

    Motion& motionFor(PlayerObject* p) { return motions[{static_cast<int>(modeOf(p)), arcKey(p)}]; }

    void watchMotion(PlayerObject* p) {
        int mode = modeOf(p);
        float x = p->getPositionX(), y = p->getPositionY();
        float up = p->m_isUpsideDown ? -1.f : 1.f;
        float dx = (x - last.x) * direction;
        if (dx >= 0.f && dx < 0.3f) return;   // barely moved, wait for more

        bool usable = last.mode == mode && last.flipped == p->m_isUpsideDown && dx < 20.f && !p->m_isOnGround;
        float slope = usable ? (y - last.y) * up / dx : 0.f;
        if (usable && std::abs(slope) < 6.f && last.steps > 0) {
            Motion& m = motionFor(p);
            float bend = (slope - last.slope) / dx;
            auto blend = [](float& value, float sample) { value = value == 0.f ? sample : value * 0.9f + sample * 0.1f; };
            bool clicked = holding && !last.down;
            if (clicked && (mode == UFO || mode == ROBOT) && slope > 0.f) blend(m.kick, slope);
            else if (std::abs(bend) < 0.2f) {
                if (mode == SHIP && holding && bend > 0.f) blend(m.lift, bend);
                // ball and swing fall towards whichever way gravity points now
                else if (!holding || mode == BALL || mode == SWING) { if (bend < 0.f) blend(m.fall, bend); }
            }
            m.limit = std::max(m.limit, std::abs(slope));
        }
        last = {x, y, slope, mode, usable ? last.steps + 1 : 0, p->m_isUpsideDown, holding};
    }

    void drawMotion(PlayerObject* p) {
        int mode = modeOf(p);
        if (mode == CUBE || mode == WAVE) return;
        CCPoint from = p->getPosition();
        float up = p->m_isUpsideDown ? -1.f : 1.f;
        ccColor4F green{0.2f, 1.f, 0.3f, 1.f}, red{1.f, 0.1f, 0.1f, 1.f};
        float half = p->m_vehicleSize < 1.f ? 9.f : 15.f;

        auto hit = [&](float x, float y) {
            for (auto const& [shape, kind] : seen)
                if (kind < 2 && shape.overlaps(x - half + 3.f, x + half - 3.f, y - half + 3.f, y + half - 3.f)) return true;
            return false;
        };

        if (mode == SPIDER) {
            // a click jumps straight to the first thing on the far side
            float reach = 0.f;
            while (reach < 130.f && !hit(0.f, reach)) reach += 5.f;
            draw->drawSegment(from, CCPoint{from.x, from.y + up * reach}, 0.8f, green);
            return;
        }

        Motion const& m = motionFor(p);
        if (m.fall == 0.f) return;   // not measured yet

        // pressed (1) and released (0)
        for (int press = 0; press < 2; press++) {
            if ((mode == SHIP && press && m.lift == 0.f) || ((mode == UFO || mode == ROBOT) && press && m.kick == 0.f)) continue;
            float slope = last.slope, y = 0.f;
            if (press && (mode == UFO || mode == ROBOT)) slope = m.kick;
            CCPoint previous = from;
            for (float x = 5.f; x <= 150.f; x += 5.f) {
                float bend = m.fall;
                if (press && mode == SHIP) bend = m.lift;
                if (press && (mode == BALL || mode == SWING)) bend = -m.fall;   // gravity flips
                if (press && mode == ROBOT && x <= 60.f) bend = 0.f;           // boost while held
                slope += bend * 5.f;
                if (m.limit > 0.f) slope = std::clamp(slope, -m.limit, m.limit);
                y += slope * 5.f;
                bool crashed = hit(x, y);
                CCPoint now{from.x + direction * x, from.y + up * y};
                draw->drawSegment(previous, now, 0.8f, crashed ? red : green);
                if (crashed) break;
                previous = now;
            }
        }
    }

    void showSight(PlayerObject* p, bool jumpHits, bool pressing, float ahead, float rise,
        bool holdHits, bool releaseHits, float arcEnd) {
        if (!draw) return;
        draw->clear();
        ccColor4F colors[3] = {{0.2f, 0.6f, 1.f, 1.f}, {1.f, 0.2f, 0.2f, 1.f}, {1.f, 0.9f, 0.1f, 1.f}};
        CCPoint origin = p->getPosition();
        float flip = p->m_isUpsideDown ? -1.f : 1.f;
        auto world = [&](float x, float y) { return CCPoint{origin.x + direction * x, origin.y + flip * y}; };
        for (auto const& [shape, kind] : seen) {
            std::vector<CCPoint> points;
            float w = shape.right - shape.left, h = shape.high - shape.low;
            if (shape.form == Shape::CIRCLE) {
                for (int n = 0; n < 20; n++) {
                    float angle = n * 6.2831853f / 20.f;
                    points.push_back(world(shape.left + w / 2.f + std::cos(angle) * w / 2.f,
                        shape.low + h / 2.f + std::sin(angle) * h / 2.f));
                }
            } else {
                float xs[4] = {shape.left, shape.right, shape.right, shape.left};
                float ys[4] = {shape.low, shape.low, shape.high, shape.high};
                for (int n = 0; n < 4; n++) {
                    // a slope leaves out the corner opposite its right angle
                    bool opposite = (xs[n] == shape.left) == (shape.sx > 0.f) && (ys[n] == shape.low) == (shape.sy > 0.f);
                    if (shape.form != Shape::SLOPE || !opposite) points.push_back(world(xs[n], ys[n]));
                }
            }
            for (size_t n = 0; n < points.size(); n++)
                draw->drawSegment(points[n], points[(n + 1) % points.size()], 0.6f, colors[kind]);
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
        drawMotion(p);
        if (modeOf(p) != CUBE) return;
        Arc arc = arcs[arcKey(p)];
        if (arc.length <= 0.f) return;
        float up = p->m_isUpsideDown ? -1.f : 1.f;
        ccColor4F color = jumpHits ? ccColor4F{1.f, 0.1f, 0.1f, 1.f} : ccColor4F{0.2f, 1.f, 0.3f, 1.f};
        // while holding in mid-air, this is the next jump, starting where it will land
        from = CCPoint{from.x + direction * ahead, from.y + up * rise};
        CCPoint last = from;
        for (int n = 1; n <= 12; n++) {
            float t = n / 12.f * arcEnd / arc.length;
            CCPoint next{from.x + direction * arc.length * t, from.y + up * 4.f * arc.height * t * (1.f - t)};
            draw->drawSegment(last, next, 0.8f, color);
            last = next;
        }
    }

    // fake orbs: for each orb, compare how far it gets using it against skipping it
    struct OrbTest { float x = 0.f, reach[2] = {0.f, 0.f}; int fails[2] = {0, 0}; int skip = 0; };
    std::map<GameObject*, OrbTest> orbs;
    std::vector<GameObject*> met;   // orbs reached in this attempt

    bool skipping(GameObject* orb, float orbX) {
        if (!orb) return false;
        OrbTest& test = orbs[orb];
        test.x = orbX;
        if (std::find(met.begin(), met.end(), orb) == met.end()) met.push_back(orb);
        return test.skip == 1;
    }

    // call on every death
    void judgeOrbs(float deathX) {
        for (auto orb : met) {
            OrbTest& test = orbs[orb];
            int way = test.skip;
            test.reach[way] = std::max(test.reach[way], deathX);
            // dying long after an orb says nothing bad about the choice made there
            if (deathX - test.x > 450.f || ++test.fails[way] < 6) continue;
            if (test.fails[1 - way] == 0) test.skip = 1 - way;   // try the other way
            else test.skip = test.reach[1] > test.reach[0];
            if (test.fails[0] >= 18 && test.fails[1] >= 18) test = {test.x};   // still stuck: start over
        }
        met.clear();
    }

    struct View {
        State state;
        bool orbClose = false;
        GameObject* orb = nullptr;   // the orb in reach
        float orbX = 0.f;
        bool jumpHits = false;
        float ahead = 0.f, rise = 0.f;   // where the jump being judged would start
        bool holdHits = false, releaseHits = false;   // wave paths
        float arcEnd = 0.f;                           // where the jump curve lands or crashes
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
        std::vector<Shape> blocks, spikes;   // what the jump curve can land on or hit
        float floorGap = 135.f, ceilingGap = 135.f, otherHazard = 450.f;

        for (auto object : CCArrayExt<GameObject*>(objects)) {
            auto type = object->m_objectType;
            if (type == GameObjectType::Decoration || object->m_isTrigger || object->m_isGroupDisabled
                || object->m_isNoTouch) continue;   // no-touch objects are pure decoration

            float rough = object->getPositionX() - from.x;
            if (rough < -600.f || rough > 600.f) continue;

            CCRect box = object->getObjectRect();
            // x counts forwards in the direction of travel, y is "up" for the current gravity
            float left = box.getMinX() - from.x, right = box.getMaxX() - from.x;
            if (direction < 0.f) { std::swap(left, right); left = -left; right = -right; }
            float low = (box.getMinY() - from.y) * up, high = (box.getMaxY() - from.y) * up;
            if (low > high) std::swap(low, high);

            Shape shape{left, right, low, high};
            if (object->m_objectRadius > 0.f) {
                // saw blades and other round hazards
                float r = object->m_objectRadius * std::max(std::abs(object->getScaleX()), std::abs(object->getScaleY()));
                float cx = (left + right) / 2.f, cy = (low + high) / 2.f;
                shape = {cx - r, cx + r, cy - r, cy + r, Shape::CIRCLE};
                left = shape.left; right = shape.right; low = shape.low; high = shape.high;
            } else if (type == GameObjectType::Slope) {
                // unturned, a slope's right angle is bottom right. apply its flips, then its rotation
                float cx = object->isFlipX() ? -1.f : 1.f, cy = object->isFlipY() ? 1.f : -1.f;
                int turns = (static_cast<int>(std::lround(object->getRotation() / 90.f)) % 4 + 4) % 4;
                for (int n = 0; n < turns; n++) { float old = cx; cx = cy; cy = -old; }
                shape.form = Shape::SLOPE;
                shape.sx = cx * direction;
                shape.sy = cy * up;
            }

            int kind = 3;
            if (type == GameObjectType::Solid || type == GameObjectType::Slope) kind = 0;
            else if (type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard) kind = 1;
            else if (isOrb(type)) kind = 2;

            if (kind == 1 && arc.length > 0.f) {
                if (shape.overlaps(-half, 60.f + half, -half, half)) runHits = true;
                if (shape.overlaps(arc.length - half, arc.length + 30.f + half, -half, half)) landHits = true;
            }

            if (arc.length > 0.f && right > -30.f && left < 600.f) {
                if (kind == 1) spikes.push_back(shape);
                else if (kind == 0) blocks.push_back(shape);
            }

            if (modeOf(p) == WAVE && (kind == 0 || kind == 1) && right > -15.f && left < 75.f) {
                float size = p->m_vehicleSize < 1.f ? 3.f : 5.f;
                float steep = p->m_vehicleSize < 1.f ? 2.f : 1.f;
                for (float dx = 0.f; dx <= 60.f; dx += 3.f) {
                    float rise = steep * dx;
                    if (shape.overlaps(dx - size, dx + size, rise - size, rise + size)) view.holdHits = true;
                    if (shape.overlaps(dx - size, dx + size, -rise - size, -rise + size)) view.releaseHits = true;
                }
            }

            if (kind == 2 && right > -30.f && left < 60.f && high > -90.f && low < 90.f) {
                view.orbClose = true;
                view.orb = object;
                view.orbX = object->getPositionX();
            }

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

            if (kind < 3 && right > -30.f && left < 450.f && high > -135.f && low < 135.f) seen.push_back({shape, kind});

            for (int c = 0; c < COLS; c++) {
                float cell = -30.f + c * 30.f;
                if (right <= cell || left >= cell + 30.f) continue;
                for (int r = 0; r < ROWS; r++) {
                    float bottom = -135.f + r * 30.f;
                    if (!shape.overlaps(cell, cell + 30.f, bottom, bottom + 30.f)) continue;
                    grid[(c * ROWS + r) * KINDS + kind] = 1;
                }
            }
        }

        // follow the jump a few units at a time until it lands on something or hits something
        if (arc.length > 0.f) {
            float before = view.rise;
            for (float dx = 3.f; dx <= arc.length * 2.5f; dx += 3.f) {
                float t = dx / arc.length;
                float x = view.ahead + dx;
                float height = view.rise + 4.f * arc.height * t * (1.f - t);
                view.arcEnd = dx;
                float x0 = x - half, x1 = x + half;

                bool landed = false;
                if (t > 0.5f) {
                    // coming down onto a block or slope, or back to the level's floor
                    for (auto const& b : blocks) {
                        if (x1 <= b.left || x0 >= b.right || (b.form == Shape::SLOPE && b.sy > 0.f)) continue;
                        float surface = std::max(b.top(x0), b.top(x1));
                        float give = b.form == Shape::SLOPE ? 15.f : 9.f;
                        if (before - half >= surface - give && height - half <= surface) landed = true;
                    }
                    if (!p->m_isUpsideDown && from.y + height <= 105.f) landed = true;
                }
                if (landed) break;

                for (auto const& b : spikes)
                    if (b.overlaps(x0, x1, height - half, height + half)) jumpHits = true;
                // running into the side or underside of a block (slopes can be ridden up)
                for (auto const& b : blocks) {
                    if (b.form == Shape::SLOPE && b.sy < 0.f) continue;
                    if (b.overlaps(x0, x1, height - half + 9.f, height + half - 5.f)) jumpHits = true;
                }
                if (jumpHits) break;
                before = height;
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

    // the best path so far, as button changes at exact physics steps from the level start
    struct Path {
        std::vector<std::pair<int, bool>> events;
        int end = 0;       // step where that run ended
        float reach = 0.f; // how far it got
    };
    Path path;
    std::vector<std::pair<int, bool>> current;
    bool fromStart = false, inStep = false, following = false;
    size_t next = 0;
    int margin = 120, fails = 0;   // how many steps before the old death the AI takes over

    std::filesystem::path pathFile() {
        auto result = file;
        result += ".path";
        return result;
    }

    void savePath() {
        std::ofstream out(pathFile(), std::ios::binary);
        out << path.end << ' ' << path.reach << '\n';
        for (auto const& [step, down] : path.events) out << step << ' ' << down << '\n';
    }

    void loadPath() {
        path = {};
        margin = 120;
        fails = 0;
        std::ifstream in(pathFile());
        if (!(in >> path.end >> path.reach)) return;
        int step; bool down;
        while (in >> step >> down) path.events.push_back({step, down});
    }

    // an attempt from the start is over: keep it if it beat the path, otherwise give the AI more room
    void judgePath(float x, bool finished) {
        if (!fromStart) return;
        if (finished || x > path.reach + 15.f) {
            path = {current, finished ? 100000000 : tick, x};
            margin = finished ? 0 : 120;
            fails = 0;
            savePath();
        } else if (++fails % 15 == 0) {
            margin = std::min(std::max(margin * 2, 60), path.end);
        }
    }

    void button(GJBaseGameLayer* layer, bool down) {
        holding = down;
        layer->handleButton(down, 1, true);
    }
}

class $modify(GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        if (zero::fromStart && button == 1 && isPlayer1) {
            zero::current.push_back({zero::inStep ? zero::tick - 1 : zero::tick, down});
        }
        if (zero::teaching && button == 1 && isPlayer1) {
            zero::userDown = down;
            if (down) zero::userPressed = true;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto play = PlayLayer::get();
        auto player = m_player1;

        // practice only, so nothing counts as a completion for spaceuks
        if (zero::agent && play == static_cast<GJBaseGameLayer*>(this) && play->m_isPracticeMode
            && player && !player->m_isDead) {
            // switching teaching on or off takes effect at the next respawn
            if (zero::flag("teach") != zero::teaching) zero::paused = true;
            bool enabled = zero::teaching || zero::flag("enabled");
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
            if (!zero::paused) zero::watchMotion(player);
            if (zero::tick == 0) zero::fromStart = player->getPositionX() < 50.f;

            // replay the proven part of the path, then hand over to the AI
            zero::following = !zero::paused && !zero::teaching && zero::fromStart
                && zero::flag("follow-path") && zero::tick < zero::path.end - zero::margin;
            if (zero::following) {
                while (zero::next < zero::path.events.size() && zero::path.events[zero::next].first <= zero::tick) {
                    zero::button(this, zero::path.events[zero::next++].second);
                }
                // keep the boxes and lines up to date while replaying
                if (zero::tick % 4 == 0 && zero::flag("show-sight")) {
                    auto view = zero::look(m_objects, player, nullptr);
                    zero::showSight(player, view.jumpHits, zero::holding, view.ahead, view.rise,
                        view.holdHits, view.releaseHits, view.arcEnd);
                }
            }
            if (!zero::paused && !zero::following && zero::tick % zero::whole("reaction-ticks") == 0) {
                float x = player->getPositionX();
                if (std::abs(x - zero::lastX) > 0.5f) zero::direction = x > zero::lastX ? 1.f : -1.f;
                zero::lastX = x;

                auto view = zero::look(m_objects, player, m_gameState.m_isDualMode ? m_player2 : nullptr);
                auto mode = static_cast<zero::Mode>(view.state.mode);

                bool flying = mode == zero::SHIP || mode == zero::UFO || mode == zero::WAVE || mode == zero::SWING;
                // the robot's jump height depends on how long the button stays down
                bool canAct = flying || player->m_isOnGround || view.orbClose
                    || ((mode == zero::ROBOT || mode == zero::CUBE) && zero::holding);
                // an orb being tested as fake: leave the button alone until past it
                bool skipOrb = zero::flag("skip-fake-orbs") && zero::skipping(view.orb, view.orbX);
                if (skipOrb && !player->m_isOnGround && !flying) canAct = false;
                // in these modes what matters is the click itself, not holding
                bool clicks = mode == zero::BALL || mode == zero::UFO || mode == zero::SPIDER
                    || mode == zero::SWING || view.orbClose;

                if (zero::teaching) {
                    // label the previous moment with what you did right after seeing it
                    if (zero::waiting) {
                        bool did = zero::userPressed || (!clicks && zero::userDown);
                        zero::agent->watch(zero::shownState, did, zero::shownSpot);
                    }
                    zero::userPressed = false;
                    zero::holding = zero::userDown;
                    zero::waiting = canAct;
                    if (canAct) {
                        zero::shownState = view.state;
                        zero::shownSpot = zero::spotOf(player);
                    }
                    if (zero::flag("show-sight")) zero::showSight(player, view.jumpHits, zero::holding,
                        view.ahead, view.rise, view.holdHits, view.releaseHits, view.arcEnd);
                    else if (zero::draw) zero::draw->clear();
                } else {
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
                    view.holdHits, view.releaseHits, view.arcEnd);
                else if (zero::draw) zero::draw->clear();
                }
            }
            if (!isHalfTick) zero::tick++;
        }

        zero::inStep = true;
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
        zero::inStep = false;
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
        zero::loadPath();
        zero::bestPercent = 0.f;
        zero::arcs.clear();
        zero::motions.clear();
        zero::orbs.clear();
        zero::met.clear();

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
        if (zero::teaching) {
            zero::label->setString("TEACHING: you play, Zero watches");
            return;
        }
        auto text = fmt::format("AI attempt {}  best this session {:.1f}%",
            zero::agent->episodes + 1, zero::bestPercent);
        zero::label->setString(text.c_str());
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);

        // the anticheat spike calls this too
        if (!zero::agent || zero::paused || object == m_anticheatSpike || !m_isPracticeMode || !player->m_isDead) return;
        zero::judgePath(player->getPositionX(), false);
        if (zero::teaching) {
            zero::agent->lessonOver(false, player->getPositionX());
            zero::waiting = false;
            zero::agent->save(zero::file);
            return;
        }
        if (!zero::flag("enabled")) return;
        if (!zero::agent->died(player->getPositionX())) return;
        zero::judgeOrbs(player->getPositionX());

        float percent = this->getCurrentPercent();
        zero::bestPercent = std::max(zero::bestPercent, percent);
        log::info("attempt {}: {:.2f}% (best this session {:.2f}%)", zero::agent->episodes, percent, zero::bestPercent);
        if (zero::agent->episodes % 25 == 0) zero::agent->save(zero::file);
    }

    void levelComplete() {
        if (zero::agent && m_isPracticeMode && !zero::paused && zero::teaching) {
            zero::judgePath(m_player1->getPositionX(), true);
            zero::agent->lessonOver(true, m_player1->getPositionX());
            zero::agent->save(zero::file);
        } else if (zero::agent && m_isPracticeMode && !zero::paused && zero::flag("enabled")) {
            zero::judgePath(m_player1->getPositionX(), true);
            zero::agent->completed();
            zero::agent->save(zero::file);
            log::info("level completed on attempt {}", zero::agent->episodes);
        }
        PlayLayer::levelComplete();
    }

    void resetLevel() {
        zero::holding = false;
        zero::teaching = zero::flag("teach");
        zero::paused = !zero::teaching && !zero::flag("enabled");
        zero::userDown = zero::userPressed = zero::waiting = false;
        zero::tick = 0;
        zero::direction = 1.f;
        zero::lastX = 0.f;
        zero::flight = {};
        zero::last = {};
        zero::met.clear();
        if (zero::agent) zero::agent->forget();
        PlayLayer::resetLevel();
        // after the reset, so the game's own button release isn't recorded
        zero::current.clear();
        zero::next = 0;
        zero::fromStart = false;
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
        ButtonSprite* teach = nullptr;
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
        auto teach = this->zeroButton(teachText(), middle - 70.f, menu_selector(ZeroPause::onZeroTeach), menu);
        m_fields->teach = static_cast<ButtonSprite*>(teach->getNormalImage());
    }

    void onZeroToggle(CCObject*) {
        Mod::get()->setSettingValue<bool>("enabled", !zero::flag("enabled"));
        m_fields->toggle->setString(toggleText());
    }

    static char const* teachText() { return zero::flag("teach") ? "Teach: ON" : "Teach: OFF"; }

    void onZeroTeach(CCObject*) {
        Mod::get()->setSettingValue<bool>("teach", !zero::flag("teach"));
        m_fields->teach->setString(teachText());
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
                std::filesystem::remove(zero::pathFile(), error);
                zero::path = {};
                zero::bestPercent = 0.f;
                zero::arcs.clear();
                zero::orbs.clear();
                // sit out until the next respawn
                zero::paused = true;
            });
    }
};
