#pragma once
#include <algorithm>
#include <cstddef>
#include <deque>
#include <random>
#include <unordered_set>
#include <vector>

// Track IDs are library indices, not positions in the visible queue.
class ShuffleOrder {
    std::mt19937 rng;
    std::unordered_set<int> played;
    std::deque<int> history, recent;
    std::size_t position = 0;

    void visit(int track) {
        played.insert(track);
        recent.push_front(track);
        if (recent.size() > 3) recent.pop_back();
    }
public:
    explicit ShuffleOrder(std::mt19937::result_type seed = std::random_device{}()) : rng(seed) {}

    void clear() {
        played.clear();
        history.clear();
        recent.clear();
        position = 0;
    }
    int current() const { return history.empty() ? -1 : history[position]; }
    bool canPrevious() const { return position > 0; }
    int previous() {
        if (!canPrevious()) return -1;
        const int track = history[--position];
        visit(track);
        return track;
    }
    void select(int track) {
        if (!history.empty()) history.resize(position + 1); // Branch after a manual choice.
        if (current() != track) history.push_back(track);
        if (history.size() > 1024) history.pop_front();
        position = history.size() - 1;
        visit(track);
    }
    bool canNext(const std::vector<int>& queue) const {
        return (!history.empty() && position + 1 < history.size()) || queue.size() > 1;
    }
    int next(const std::vector<int>& queue) {
        if (!canNext(queue)) return -1;
        if (!history.empty() && position + 1 < history.size()) {
            const int track = history[++position];
            visit(track);
            return track;
        }
        if (std::all_of(queue.begin(), queue.end(), [&](int i) { return played.count(i) != 0; }))
            played.clear();

        // Prefer any track outside the recent window, then relax oldest first.
        std::vector<int> choices;
        auto best = recent.begin();
        for (const int track : queue) {
            if (played.count(track)) continue;
            const auto rank = std::find(recent.begin(), recent.end(), track);
            if (rank > best) { choices.clear(); best = rank; }
            if (rank == best) choices.push_back(track);
        }
        const int track = choices[std::uniform_int_distribution<std::size_t>(0, choices.size() - 1)(rng)];
        select(track);
        return track;
    }
    void remap(const std::vector<int>& oldToNew) {
        if (current() >= 0 && oldToNew[current()] < 0) { clear(); return; }
        std::unordered_set<int> retained;
        for (const int track : played)
            if (oldToNew[track] >= 0) retained.insert(oldToNew[track]);
        played.swap(retained);
        for (int& track : recent) track = oldToNew[track];
        recent.erase(std::remove(recent.begin(), recent.end(), -1), recent.end());
        std::deque<int> kept;
        std::size_t currentPosition = 0;
        for (std::size_t i = 0; i < history.size(); ++i) {
            const int track = oldToNew[history[i]];
            if (track >= 0 && (kept.empty() || kept.back() != track)) kept.push_back(track);
            if (i == position) currentPosition = kept.size() - 1;
        }
        history.swap(kept);
        position = currentPosition;
    }
};
