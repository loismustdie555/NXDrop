// SPDX-License-Identifier: GPL-2.0-only
#include "core/hub.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"

namespace nxd {

Job* Hub::find(u32 id) {
    for (Job& j : jobs_) if (j.id == id) return &j;
    return nullptr;
}

void Hub::setLink(Link l, int usbSpeed, std::string note) {
    std::lock_guard g(m_);
    if (link_ == l && usbSpeed_ == usbSpeed && linkNote_ == note) return;
    link_ = l;
    usbSpeed_ = usbSpeed;
    linkNote_ = std::move(note);
    generation_++;
}

u32 Hub::begin(JobKind k, std::string name, std::string where, u64 total, bool totalKnown) {
    std::lock_guard g(m_);
    Job j;
    j.id = nextId_++;
    j.kind = k;
    j.name = std::move(name);
    j.where = std::move(where);
    j.total = total;
    j.totalKnown = totalKnown;
    j.started = lastMove_ = nowSeconds();
    // Old finished entries go first; a running one is never dropped.
    while (jobs_.size() >= kKeep && jobs_.back().state != JobState::Running && jobs_.back().state != JobState::Finishing) jobs_.pop_back();
    jobs_.push_front(std::move(j));
    generation_++;
    return jobs_.front().id;
}

void Hub::progress(u32 id, u64 done) {
    std::lock_guard g(m_);
    Job* j = find(id);
    if (!j || done < j->done) return;
    const double now = nowSeconds();
    if (now - lastMove_ > 1.5) { speedAt_ = 0; speedBytes_ = 0; }
    speedBytes_ += done - j->done;
    bytesDone_ += done - j->done;
    j->done = done;
    lastMove_ = now;
    if (speedAt_ == 0) { speedAt_ = now; speedBytes_ = 0; }
    else if (now - speedAt_ >= 0.5) {
        const double v = double(speedBytes_) / (now - speedAt_);
        speed_ = speed_ <= 0 ? v : speed_ * 0.7 + v * 0.3;
        speedAt_ = now;
        speedBytes_ = 0;
    }
}

void Hub::rename(u32 id, std::string name) {
    std::lock_guard g(m_);
    if (Job* j = find(id)) { j->name = std::move(name); generation_++; }
}

void Hub::state(u32 id, JobState s, std::string note) {
    textSeen(note);
    std::lock_guard g(m_);
    Job* j = find(id);
    if (!j || j->state == JobState::Done || j->state == JobState::Failed || j->state == JobState::Cancelled) return;
    j->state = s;
    if (!note.empty()) j->note = std::move(note);
    lastMove_ = nowSeconds();
    generation_++;
    if (s == JobState::Finishing || s == JobState::Running) return;
    j->ended = lastMove_;
    if (s == JobState::Done || s == JobState::Asking) filesDone_++;
    if (s == JobState::Failed) filesFailed_++;
}

void Hub::amend(u32 id, JobState s, std::string note) {
    textSeen(note);
    std::lock_guard g(m_);
    Job* j = find(id);
    if (!j) return;
    if (s == JobState::Damaged || s == JobState::Failed) { filesFailed_++; if (filesDone_ && j->state != JobState::Running) filesDone_--; }
    j->state = s;
    j->note = std::move(note);
    j->ended = nowSeconds();
    generation_++;
}

Hub::View Hub::view(size_t maxRecent) {
    std::lock_guard g(m_);
    View v;
    v.link = link_;
    v.usbSpeed = usbSpeed_;
    v.linkNote = linkNote_;
    v.filesDone = filesDone_;
    v.filesFailed = filesFailed_;
    v.bytesDone = bytesDone_;
    v.generation = generation_;
    for (const Job& j : jobs_) {
        if (j.state == JobState::Running || j.state == JobState::Finishing) v.running.push_back(j);
        else if (v.recent.size() < maxRecent) v.recent.push_back(j);
    }
    if (nowSeconds() - lastMove_ > 3 && v.running.empty()) speed_ = 0;
    v.speed = speed_;
    return v;
}

bool Hub::busy() {
    std::lock_guard g(m_);
    for (const Job& j : jobs_) if (j.state == JobState::Running || j.state == JobState::Finishing) return true;
    return false;
}

double Hub::idleFor() {
    std::lock_guard g(m_);
    return nowSeconds() - lastMove_;
}

}  // namespace nxd
