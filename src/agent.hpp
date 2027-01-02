#pragma once
// Deep Q-learning (double DQN, n-step returns, Adam, replay). It only learns from playing:
// no level search, no save states, no simulating ahead.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <random>
#include <unordered_map>
#include <utility>
#include <vector>

namespace zero {
    enum Mode { CUBE, SHIP, BALL, UFO, WAVE, ROBOT, SPIDER, SWING, MODES };

    constexpr int COLS = 16, ROWS = 9, KINDS = 4;   // solid, hazard, orb, pad/portal
    constexpr int GRID = COLS * ROWS * KINDS;
    constexpr int EXTRA = 32;
    constexpr int PLACES = 2048;                    // where in the level we are, one slot per block
    constexpr int INPUTS = GRID + EXTRA + PLACES;
    constexpr int HIDDEN = 64;

    // only non-zero inputs are stored, which keeps memory and CPU use low
    struct State {
        std::vector<std::pair<std::uint16_t, float>> on;
        int mode = CUBE;
        void set(int i, float v) { if (v != 0.f) on.push_back({static_cast<std::uint16_t>(i), v}); }
    };

    // one shared layer that learns what obstacles look like, and one output head per gamemode
    constexpr int B1 = INPUTS * HIDDEN;
    constexpr int W2 = B1 + HIDDEN;
    constexpr int B2 = W2 + MODES * 2 * HIDDEN;
    constexpr int PARAMS = B2 + MODES * 2;
    using Hidden = std::array<float, HIDDEN>;

    inline std::array<float, 2> forward(std::vector<float> const& p, State const& s, Hidden& h) {
        for (int j = 0; j < HIDDEN; j++) h[j] = p[B1 + j];
        for (auto [i, v] : s.on) {
            float const* w = &p[i * HIDDEN];
            for (int j = 0; j < HIDDEN; j++) h[j] += v * w[j];
        }
        for (int j = 0; j < HIDDEN; j++) h[j] = h[j] > 0.f ? h[j] : 0.01f * h[j];
        std::array<float, 2> q{p[B2 + s.mode * 2], p[B2 + s.mode * 2 + 1]};
        for (int a = 0; a < 2; a++)
            for (int j = 0; j < HIDDEN; j++) q[a] += p[W2 + (s.mode * 2 + a) * HIDDEN + j] * h[j];
        return q;
    }

    class Agent {
        struct Pending { State s; int a; float r; };
        struct Step { State s; int a; float r; State next; float discount; };
        static constexpr int NSTEP = 8;
        static constexpr float GAMMA = 0.99f, ALIVE = 0.02f;
        static constexpr std::uint32_t MAGIC = 0x5A45524F;

        std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<float> unit{0.f, 1.f};
        std::vector<float> net = std::vector<float>(PARAMS), target, grad = std::vector<float>(PARAMS),
            m = std::vector<float>(PARAMS), v = std::vector<float>(PARAMS);
        std::vector<char> touched = std::vector<char>(INPUTS);
        std::deque<Pending> pending;
        std::deque<Step> memory, fatal;
        // moves from the furthest attempt, so a good click isn't lost after the next death
        std::vector<std::pair<State, int>> run, proven, lessons;
        struct Shown { State s; int a; std::uint64_t spot; };
        std::vector<Shown> lesson;   // what you are doing in this attempt
        // dead ends: for a spot, bit 1 = "not pressing there dies", bit 2 = "pressing there dies"
        std::unordered_map<std::uint64_t, std::uint8_t> dead;
        struct Choice { std::uint64_t spot; int a; bool forced; };
        std::vector<Choice> trail;

        // blame the last choice. if both choices at a spot die, the spot is hopeless,
        // so blame the choice that led into it, and so on backwards
        void backtrack() {
            for (auto it = trail.rbegin(); it != trail.rend(); ++it) {
                auto& bits = dead[it->spot];
                bits |= 1 << it->a;
                if (it->forced) bits |= 1 << (1 - it->a);   // the other choice was never an option here
                if (bits != 3) return;
            }
            // everything looks impossible, so some mark must be wrong. start this memory over
            if (!trail.empty()) dead.clear();
        }
        int decisions = 0, updates = 0;

        void adam(int from, int count, float step) {
            for (int i = from; i < from + count; i++) {
                float g = grad[i];
                grad[i] = 0.f;
                m[i] = 0.9f * m[i] + 0.1f * g;
                v[i] = 0.999f * v[i] + 0.001f * g * g;
                net[i] -= step * m[i] / (std::sqrt(v[i]) + 1e-6f);
            }
        }

        void batch(int deaths) {
            if (memory.size() < 32) return;
            std::uniform_int_distribution<size_t> any{0, memory.size() - 1};
            Hidden h, unused;
            for (int n = 0; n < 32; n++) {
                Step const& t = (n < deaths && !fatal.empty())
                    ? fatal[std::uniform_int_distribution<size_t>{0, fatal.size() - 1}(rng)]
                    : memory[any(rng)];
                float value = t.r;
                if (t.discount > 0.f) {
                    auto choose = forward(net, t.next, unused);
                    value += t.discount * forward(target, t.next, unused)[choose[1] > choose[0]];
                }
                float err = std::clamp(forward(net, t.s, h)[t.a] - value, -1.f, 1.f) / 32.f;
                int head = t.s.mode * 2 + t.a;
                Hidden back;
                for (int j = 0; j < HIDDEN; j++) {
                    back[j] = err * net[W2 + head * HIDDEN + j] * (h[j] > 0.f ? 1.f : 0.01f);
                    grad[W2 + head * HIDDEN + j] += err * h[j];
                    grad[B1 + j] += back[j];
                }
                grad[B2 + head] += err;
                for (auto [i, x] : t.s.on) {
                    touched[i] = 1;
                    for (int j = 0; j < HIDDEN; j++) grad[i * HIDDEN + j] += x * back[j];
                }
            }
            // practise the best attempt and your lessons: the move made there should beat the other one
            for (auto const* source : {&proven, &lessons}) {
                if (source->empty()) continue;
                std::uniform_int_distribution<size_t> good{0, source->size() - 1};
                for (int n = 0; n < 12; n++) {
                    auto const& [s, a] = (*source)[good(rng)];
                    auto q = forward(net, s, h);
                    if (q[a] > q[1 - a] + 0.1f) continue;
                    Hidden back{};
                    for (int side = 0; side < 2; side++) {
                        int head = s.mode * 2 + side;
                        float err = (side == a ? -1.f : 1.f) / 32.f;
                        for (int j = 0; j < HIDDEN; j++) {
                            back[j] += err * net[W2 + head * HIDDEN + j] * (h[j] > 0.f ? 1.f : 0.01f);
                            grad[W2 + head * HIDDEN + j] += err * h[j];
                        }
                        grad[B2 + head] += err;
                    }
                    for (int j = 0; j < HIDDEN; j++) grad[B1 + j] += back[j];
                    for (auto [i, x] : s.on) {
                        touched[i] = 1;
                        for (int j = 0; j < HIDDEN; j++) grad[i * HIDDEN + j] += x * back[j];
                    }
                }
            }
            updates++;
            float t = static_cast<float>(std::min(updates, 100000));
            float step = 0.001f * std::sqrt(1.f - std::pow(0.999f, t)) / (1.f - std::pow(0.9f, t));
            for (int i = 0; i < INPUTS; i++) {
                if (!touched[i]) continue;
                touched[i] = 0;
                adam(i * HIDDEN, HIDDEN, step);
            }
            adam(B1, PARAMS - B1, step);
            if (updates % 300 == 0) target = net;
        }

        // turn the oldest pending move into a training example
        void settle(State const* next) {
            float sum = 0.f, g = 1.f;
            for (auto const& p : pending) { sum += g * p.r; g *= GAMMA; }
            auto& first = pending.front();
            memory.push_back({std::move(first.s), first.a, sum, next ? *next : State{}, next ? g : 0.f});
            pending.pop_front();
            if (memory.size() > 30000) memory.pop_front();
        }

        bool finish(float reward) {
            if (pending.empty()) return false;
            pending.back().r = reward;
            while (!pending.empty()) {
                bool closeToEnd = pending.size() <= 4;
                settle(nullptr);
                if (reward < 0.f && closeToEnd) fatal.push_back(memory.back());
            }
            while (fatal.size() > 1000) fatal.pop_front();
            episodes++;
            for (int i = 0; i < training; i++) batch(8);
            return true;
        }

    public:
        int episodes = 0;
        int training = 48;       // batches after each death
        bool useMemory = true;   // the dead-end memory
        float bestX = 0.f;   // furthest point reached
        int sinceBest = 0;   // attempts since that improved

        Agent() {
            std::normal_distribution<float> init{0.f, 0.05f};
            for (int i = 0; i < B1; i++) net[i] = init(rng);
            for (int i = W2; i < B2; i++) net[i] = init(rng);
            target = net;
        }

        // returns 1 to press, 0 to leave the button up
        int act(State const& s, float explore, float pressChance, std::uint64_t spot, int force = -1) {
            if (pending.size() == NSTEP) settle(&s);
            Hidden h;
            auto q = forward(net, s, h);
            int a = unit(rng) < explore ? unit(rng) < pressChance : q[1] > q[0];
            // never repeat a choice already known to die from this spot
            if (auto it = dead.find(spot); useMemory && it != dead.end() && it->second != 3 && (it->second & (1 << a))) a = 1 - a;
            if (force >= 0) a = force;
            trail.push_back({spot, a, force >= 0});
            pending.push_back({s, a, ALIVE});
            if (run.size() < 20000) run.push_back({s, a});
            if (++decisions % 8 == 0) batch(4);
            return a;
        }

        // explore very little where it already survives, and much more near where it keeps dying
        float exploration(float x, float safe, float wild, float start) const {
            // if it has been stuck for a while, start experimenting earlier
            float frontier = bestX * (sinceBest > 150 ? start * 0.7f : start);
            return x < frontier ? safe : wild;
        }

        bool died(float x) {
            if (pending.empty()) return false;
            // as far as ever: keep everything except the last moves, which led to the death
            if (x >= bestX - 15.f && run.size() > 10) proven.assign(run.begin(), run.end() - 10);
            run.clear();
            if (useMemory) backtrack();
            trail.clear();
            finish(-1.f);
            if (x > bestX + 15.f) { bestX = x; sinceBest = 0; }
            else sinceBest++;
            return true;
        }

        // teaching: remember what you did in a situation
        void watch(State const& s, int a, std::uint64_t spot) {
            if (lesson.size() < 20000) lesson.push_back({s, a, spot});
        }

        // your attempt ended. if you died, the last moves are the mistake, so drop them
        void lessonOver(bool finished, float x) {
            size_t keep = finished ? lesson.size() : lesson.size() > 10 ? lesson.size() - 10 : 0;
            for (size_t i = 0; i < keep; i++) {
                auto& shown = lesson[i];
                // you proved this works, so the death memory must not forbid it
                if (auto it = dead.find(shown.spot); it != dead.end()) it->second &= ~(1 << shown.a);
                lessons.push_back({shown.s, shown.a});
            }
            if (lessons.size() > 6000) lessons.erase(lessons.begin(), lessons.end() - 6000);
            lesson.clear();
            if (keep == 0) return;
            bestX = std::max(bestX, x);
            // studying needs a few memories in the replay buffer
            for (size_t i = 0; i < std::min<size_t>(keep, 200); i++) {
                auto const& [s, a] = lessons[lessons.size() - 1 - i];
                memory.push_back({s, a, ALIVE, State{}, 0.f});
            }
            for (int i = 0; i < 300; i++) batch(0);
        }

        void completed() { proven = run; run.clear(); trail.clear(); finish(1.f); }
        void forget() { pending.clear(); run.clear(); trail.clear(); lesson.clear(); }

        void save(std::filesystem::path const& file) const {
            auto temp = file;
            temp += ".tmp";
            {
                std::ofstream out(temp, std::ios::binary);
                auto put = [&](auto const& x) { out.write(reinterpret_cast<char const*>(&x), sizeof x); };
                put(MAGIC); put(episodes); put(bestX); put(sinceBest);
                out.write(reinterpret_cast<char const*>(net.data()), PARAMS * sizeof(float));
                std::uint32_t count = static_cast<std::uint32_t>(dead.size());
                put(count);
                for (auto const& [spot, bits] : dead) { put(spot); put(bits); }
                put(static_cast<std::uint32_t>(lessons.size()));
                for (auto const& [s, a] : lessons) {
                    put(s.mode); put(a); put(static_cast<std::uint32_t>(s.on.size()));
                    for (auto const& [i, v] : s.on) { put(i); put(v); }
                }
                if (!out) return;
            }
            std::error_code error;
            std::filesystem::rename(temp, file, error);
        }

        void load(std::filesystem::path const& file) {
            std::ifstream in(file, std::ios::binary);
            if (!in) return;
            std::uint32_t magic = 0; int count = 0, stale = 0; float best = 0.f;
            auto get = [&](auto& x) { in.read(reinterpret_cast<char*>(&x), sizeof x); };
            get(magic); get(count); get(best); get(stale);
            std::vector<float> read(PARAMS);
            in.read(reinterpret_cast<char*>(read.data()), PARAMS * sizeof(float));
            if (!in || magic != MAGIC) return;
            net = target = read;
            episodes = count; bestX = best; sinceBest = stale;
            std::uint32_t spots = 0;
            get(spots);
            for (std::uint32_t n = 0; in && n < spots; n++) {
                std::uint64_t spot = 0; std::uint8_t bits = 0;
                get(spot); get(bits);
                if (in) dead[spot] = bits;
            }
            std::uint32_t shown = 0;
            get(shown);
            for (std::uint32_t n = 0; in && n < shown && n < 6000; n++) {
                State s; int a = 0; std::uint32_t size = 0;
                get(s.mode); get(a); get(size);
                if (!in || size > INPUTS || s.mode < 0 || s.mode >= MODES || a < 0 || a > 1) break;
                for (std::uint32_t k = 0; in && k < size; k++) {
                    std::uint16_t i = 0; float v = 0.f;
                    get(i); get(v);
                    if (i < INPUTS) s.on.push_back({i, v});
                }
                if (in) lessons.push_back({s, a});
            }
        }
    };
}
