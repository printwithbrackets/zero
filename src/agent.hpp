#pragma once
// Deep Q-learning with a one hidden layer network. No search, no save states.
#include <algorithm>
#include <array>
#include <deque>
#include <filesystem>
#include <fstream>
#include <random>
#include <vector>

namespace zero {
    constexpr int COLS = 16, ROWS = 9, KINDS = 3;
    constexpr int INPUTS = COLS * ROWS * KINDS + 6;
    constexpr int HIDDEN = 32;
    using State = std::vector<float>;

    struct Net {
        std::vector<float> w1 = std::vector<float>(INPUTS * HIDDEN);
        std::array<float, HIDDEN> b1{};
        std::array<std::array<float, HIDDEN>, 2> w2{};
        std::array<float, 2> b2{};

        std::array<float, 2> forward(State const& s, std::array<float, HIDDEN>& h) const {
            h = b1;
            for (int i = 0; i < INPUTS; i++) {
                if (s[i] == 0.f) continue;
                for (int j = 0; j < HIDDEN; j++) h[j] += s[i] * w1[i * HIDDEN + j];
            }
            auto q = b2;
            for (int j = 0; j < HIDDEN; j++) {
                h[j] = h[j] > 0.f ? h[j] : 0.01f * h[j];
                for (int a = 0; a < 2; a++) q[a] += w2[a][j] * h[j];
            }
            return q;
        }

        void learn(State const& s, int a, float target, float lr) {
            std::array<float, HIDDEN> h;
            float err = std::clamp(forward(s, h)[a] - target, -1.f, 1.f);
            std::array<float, HIDDEN> back;
            for (int j = 0; j < HIDDEN; j++) {
                back[j] = err * w2[a][j] * (h[j] > 0.f ? 1.f : 0.01f);
                w2[a][j] -= lr * err * h[j];
                b1[j] -= lr * back[j];
            }
            b2[a] -= lr * err;
            for (int i = 0; i < INPUTS; i++) {
                if (s[i] == 0.f) continue;
                for (int j = 0; j < HIDDEN; j++) w1[i * HIDDEN + j] -= lr * s[i] * back[j];
            }
        }
    };

    class Agent {
        struct Step { State s; int a; float r; State next; bool done; };
        std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<float> unit{0.f, 1.f};
        std::deque<Step> memory;
        Net net;
        State last;
        int lastAction = 0;

        void remember(float reward, State next, bool done) {
            if (last.empty()) return;
            memory.push_back({last, lastAction, reward, std::move(next), done});
            if (memory.size() > 5000) memory.pop_front();
        }

    public:
        int episodes = 0;

        Agent() {
            std::normal_distribution<float> init{0.f, 0.08f};
            for (auto& w : net.w1) w = init(rng);
            for (auto& row : net.w2) for (auto& w : row) w = init(rng);
        }

        // returns 1 to hold the button, 0 to release it
        int act(State const& s) {
            remember(0.05f, s, false);
            std::array<float, HIDDEN> h;
            auto q = net.forward(s, h);
            float explore = std::max(0.01f, 0.2f * (1.f - episodes / 2000.f));
            lastAction = unit(rng) < explore ? (unit(rng) < 0.2f) : (q[1] > q[0]);
            last = s;
            return lastAction;
        }

        void forget() { last.clear(); }

        void died() {
            if (last.empty()) return;
            remember(-1.f, State(INPUTS, 0.f), true);
            last.clear();
            episodes++;

            Net const target = net;
            std::uniform_int_distribution<size_t> pick{0, memory.size() - 1};
            std::array<float, HIDDEN> h;
            auto train = [&](Step const& t) {
                float value = t.r;
                if (!t.done) {
                    auto q = target.forward(t.next, h);
                    value += 0.98f * std::max(q[0], q[1]);
                }
                net.learn(t.s, t.a, value, 0.003f);
            };
            // the moves that led to this death, then random older ones
            for (size_t i = 0; i < std::min<size_t>(32, memory.size()); i++) train(memory[memory.size() - 1 - i]);
            for (int i = 0; i < 256; i++) train(memory[pick(rng)]);
        }

        void save(std::filesystem::path const& file) const {
            std::ofstream out(file, std::ios::binary);
            auto put = [&](auto const& x) { out.write(reinterpret_cast<char const*>(&x), sizeof x); };
            out.write(reinterpret_cast<char const*>(net.w1.data()), net.w1.size() * sizeof(float));
            put(net.b1); put(net.w2); put(net.b2); put(episodes);
        }

        void load(std::filesystem::path const& file) {
            std::ifstream in(file, std::ios::binary);
            if (!in) return;
            Net n; int count = 0;
            auto get = [&](auto& x) { in.read(reinterpret_cast<char*>(&x), sizeof x); };
            in.read(reinterpret_cast<char*>(n.w1.data()), n.w1.size() * sizeof(float));
            get(n.b1); get(n.w2); get(n.b2); get(count);
            if (in) { net = n; episodes = count; }
        }
    };
}
