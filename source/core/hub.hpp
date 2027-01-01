// NXDrop: what is going on right now. The workers write it, the screen reads it.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"
#include <deque>
#include <mutex>

namespace nxd {

enum class Link { Starting, NoCable, Waiting, Connected, Failed };
enum class JobKind { ToConsole, ToPC, Install };
enum class JobState { Running, Finishing, Asking, Done, Checked, Failed, Cancelled, Damaged };

struct Job {
    u32 id = 0;
    JobKind kind = JobKind::ToConsole;
    JobState state = JobState::Running;
    std::string name, where, note;   // file name, folder, sentence for the screen
    u64 done = 0, total = 0;
    bool totalKnown = true;
    double started = 0, ended = 0;
};

class Hub {
public:
    static constexpr size_t kKeep = 200;

    void setLink(Link l, int usbSpeed = 0, std::string note = {});
    u32 begin(JobKind k, std::string name, std::string where, u64 total, bool totalKnown = true);
    void progress(u32 id, u64 done);
    void rename(u32 id, std::string name);
    void state(u32 id, JobState s, std::string note = {});   // also ends the job unless it is Finishing
    void amend(u32 id, JobState s, std::string note = {});   // a finished job gets a new verdict (after checking)

    struct View {
        Link link = Link::Starting;
        int usbSpeed = 0;                // 2 or 3, 0 = not known
        std::string linkNote;
        std::vector<Job> running;        // usually one
        std::vector<Job> recent;         // newest first
        u32 filesDone = 0, filesFailed = 0;
        u64 bytesDone = 0;
        double speed = 0;                // bytes a second, smoothed
        u64 generation = 0;
    };
    View view(size_t maxRecent = 50);
    bool busy();                         // is anything being moved?
    double idleFor();                    // seconds since the last movement

private:
    Job* find(u32 id);
    std::mutex m_;
    std::deque<Job> jobs_;               // newest first
    Link link_ = Link::Starting;
    int usbSpeed_ = 0;
    std::string linkNote_;
    u32 nextId_ = 1, filesDone_ = 0, filesFailed_ = 0;
    u64 bytesDone_ = 0, generation_ = 0;
    double lastMove_ = 0, speedAt_ = 0, speed_ = 0;
    u64 speedBytes_ = 0;
};

}  // namespace nxd
