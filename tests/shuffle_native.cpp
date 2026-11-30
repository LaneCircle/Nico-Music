#include "../src/library/shuffle.hpp"
#include <iostream>
#include <stdexcept>

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int main() try {
    ShuffleOrder shuffle(23);
    check(shuffle.next({}) == -1, "empty queue");
    shuffle.select(7);
    check(!shuffle.canPrevious() && shuffle.next({7}) == -1, "single track must not loop");
    for (int i = 0; i < 12; ++i)
        check(shuffle.next({7, 11}) == (i % 2 ? 7 : 11), "two tracks must alternate");

    const std::vector<int> queue{9, 0, 5, 3, 8};
    for (unsigned seed = 0; seed < 32; ++seed) {
        ShuffleOrder rounds(seed);
        std::unordered_set<int> seen;
        std::deque<int> recent;
        for (int i = 0; i < 40; ++i) {
            if (i % queue.size() == 0) seen.clear();
            const int track = rounds.next(queue);
            check(std::find(queue.begin(), queue.end(), track) != queue.end(), "queue membership");
            check(seen.insert(track).second, "no duplicate within a round");
            check(std::find(recent.begin(), recent.end(), track) == recent.end(), "cross-round recency");
            recent.push_front(track);
            if (recent.size() > 3) recent.pop_back();
        }
    }

    shuffle.clear();
    shuffle.select(4);
    shuffle.select(1);
    const int draw = shuffle.next({4, 1, 7, 8});
    const int remaining = draw == 7 ? 8 : 7;
    check(draw == 7 || draw == 8, "manual selections are consumed");
    check(shuffle.previous() == 1 && shuffle.previous() == 4 && !shuffle.canPrevious(), "history backward");
    check(shuffle.next({4, 1, 7, 8}) == 1 && shuffle.next({4, 1, 7, 8}) == draw, "history forward");
    check(shuffle.next({4, 1, 7, 8}) == remaining, "browsing history must not redraw");
    check(shuffle.previous() == draw, "rewind before branch");
    shuffle.select(4);
    check(shuffle.previous() == draw, "manual selection branches without discarding earlier history");
    check(shuffle.next({4, 1, 7, 8}) == 4, "forward visits the manual selection");

    shuffle.clear();
    shuffle.select(2);
    shuffle.select(0);
    shuffle.select(3);
    shuffle.remap({-1, 2, 1, 0}); // Delete 0 and reorder the rest of the library.
    check(shuffle.current() == 0 && shuffle.previous() == 1, "history remaps and skips deleted tracks");
    check(shuffle.next({1, 0, 2, 3}) == 0, "forward history remaps");
    const int first = shuffle.next({1, 0, 2, 3});
    check(first == 2 || first == 3, "new track joins the existing round");
    check(shuffle.next({1, 0, 2, 3}) == (first == 2 ? 3 : 2), "finish the existing round after editing");
    std::cout << "OK: shuffle rounds, recency, small queues, navigation and edits\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
