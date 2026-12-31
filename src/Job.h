#pragma once
#include "Archive.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <nlohmann/json.hpp>

namespace sab {
// Single FIFO worker: packs, journal commits and reopens stay ordered. No MC pointers cross this boundary.
class Worker {
    std::mutex mx;
    std::condition_variable cv;
    std::deque<std::function<void()>> work;
    bool stop = false;
    std::thread thread;

  public:
    Worker()
        : thread([this] {
              for (;;) {
                  std::unique_lock lock(mx);
                  cv.wait(lock, [&] { return stop || !work.empty(); });
                  if (work.empty())
                      return;
                  auto f = std::move(work.front());
                  work.pop_front();
                  lock.unlock();
                  f();
              }
          }) {}
    ~Worker() {
        {
            std::lock_guard lock(mx);
            stop = true;
        }
        cv.notify_all();
        thread.join();
    }
    template <class Fn> auto run(Fn fn) {
        auto task = std::make_shared<std::packaged_task<decltype(fn())()>>(std::move(fn));
        auto future = task->get_future();
        {
            std::lock_guard lock(mx);
            work.emplace_back([task] { (*task)(); });
        }
        cv.notify_one();
        return future;
    }
};
template <class T> bool ready(std::future<T>& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}
struct Plan {
    std::string file, hash, id, worldId;
    int dim = 0, turn = 0, mirror = 0, start = 0, end = 0;
    V anchor, size;
    bool air = false;
    V world(V p) const;
    V origin() const;
    V shape() const;
    void check() const;
    std::string bounds() const;
};
struct Change {
    uint16_t index, before, after;
};
struct Ledger {
    std::vector<std::string> blocks;
    std::vector<Change> changes;
};
struct Part {
    unsigned index;
    Tile tile;
    V lo, hi;
};
struct Group {
    V lo, hi;
    std::vector<Part> parts;
};
struct Progress {
    Plan plan;
    std::string state = "running";
    int done = 0;
};
struct Page {
    Part part;
    std::vector<uint32_t> ids;
    Ledger ledger;
    bool journal = false;
};
struct Source {
    Plan plan;
    std::shared_ptr<Archive> archive;
    std::vector<Group> groups;
};
std::vector<Group> groupTiles(Model const&, Plan const&);
Source prepare(Path root, Plan plan, Check const& check);
void record(Path const&, Progress const&);
Progress recent(Path const&);
void saveLedger(Path const& dir, Part const&, Ledger const&);
Page readPage(Path const& dir, Part const&, std::shared_ptr<Archive> a);
std::vector<Group> undoGroups(Path const& dir, Plan const&);
Path history(Path const& root);
Path journal(Path const& root, std::string const& id);
} // namespace sab
