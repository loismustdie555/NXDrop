// NXDrop: the answering side of MTP. What each request looks like and which ones Windows really uses was
// learned from Atmosphere's haze (by liamwhite), its descendants and Android's open source code; the code is new.
// SPDX-License-Identifier: GPL-2.0-only
#include "mtp/responder.hpp"
#include "core/lang.hpp"
#include "core/log.hpp"
#include <algorithm>

namespace nxd {

using namespace ptp;

namespace {
constexpr u16 kProps[] = {StorageID, ObjectFormat, ProtectionStatus, ObjectSize, ObjectFileName, DateModified, ParentObject, PersistentUID};
bool hasProp(u16 p) { return std::find(std::begin(kProps), std::end(kProps), p) != std::end(kProps); }
u16 typeOf(u16 p) {
    switch (p) {
        case StorageID: case ParentObject: return tU32;
        case ObjectFormat: case ProtectionStatus: return tU16;
        case ObjectSize: return tU64;
        case PersistentUID: return tU128;
        default: return tStr;
    }
}
constexpr size_t kManyFiles = 2000;    // no dates for folders this full: each one costs a search on the card
}

Responder::Responder(Transport& t, std::vector<Store*> stores, Hub& hub, DeviceNames names)
    : t_(t), stores_(std::move(stores)), hub_(hub), names_(std::move(names)), roots_(stores_.size()) {}

u16 Responder::code(Err e) {
    switch (e) {
        case Err::Ok:        return OK;
        case Err::NotFound:  return InvalidObjectHandle;
        case Err::Full:      return StoreFull;
        case Err::Protected: return ObjectWriteProtected;
        case Err::Exists: case Err::Busy: return AccessDenied;
        case Err::TooLarge:  return ObjectTooLarge;
        case Err::BadName:   return InvalidObjectPropValue;
        case Err::CutOff:    return IncompleteTransfer;
        default:             return GeneralError;
    }
}

// ---- the main loop ----

void Responder::run() {
    for (;;) {
        Io io = t_.waitConnected();
        if (io == Io::Stopped) break;
        if (io != Io::Ok) continue;
        while (io == Io::Ok || io == Io::Woken || io == Io::Cancelled) {
            sendChanges();
            const u8* d = nullptr;
            u32 n = 0;
            io = t_.readCommand(&d, &n);
            if (io == Io::Cancelled) { t_.cancelHandled(); continue; }
            if (io != Io::Ok) continue;
            if (n < kHeader || n > 64) { if (n) logLine("mtp: %u stray bytes", unsigned(n)); continue; }
            In in{d, n};
            const u32 len = in.get<u32>();
            const u16 type = in.get<u16>();
            Request r;
            r.code = in.get<u16>();
            r.id = in.get<u32>();
            if (type != kCommand || len < kHeader || len > n) { logLine("mtp: not a command (type %u, %u bytes)", unsigned(type), unsigned(n)); continue; }
            for (u32 i = 0; i < 5 && kHeader + 4 * i + 4 <= len; i++) r.p[i] = in.get<u32>();
            const double t0 = nowSeconds();
            io = handle(r);
            if (const double dt = nowSeconds() - t0; dt > 1 || io != Io::Ok) logLine("mtp: %04x took %.2f s, end %d", r.code, dt, int(io));
            if (io == Io::Cancelled) { dropIncoming(); t_.cancelHandled(); }
        }
        closeSession();
        if (io == Io::Stopped) break;
    }
    closeSession();
}

Io Responder::handle(const Request& r) {
    if (!open_ && r.code != GetDeviceInfo && r.code != OpenSession) return respond(r, SessionNotOpen);
    if (incoming_.active && r.code != SendObject) {
        // An empty file is complete as soon as it is announced; some PCs send nothing more for it.
        if (incoming_.known && incoming_.size == 0 && incoming_.sink) {
            if (incoming_.sink->finish() == Err::Ok) incoming_.active = false;
        }
        dropIncoming();
    }
    switch (r.code) {
        case GetDeviceInfo:      return deviceInfo(r);
        case OpenSession:
            if (open_) closeSession();        // the PC started anew without saying goodbye
            open_ = true;
            logLine("mtp: session opened");
            return respond(r, OK);
        case CloseSession:       closeSession(); return respond(r, OK);
        case GetStorageIDs: {
            Out o;
            o.u32_(u32(stores_.size()));
            for (u32 i = 0; i < stores_.size(); i++) o.u32_(storageId(i));
            return reply(r, o.b);
        }
        case GetStorageInfo:     return storageInfo(r);
        case GetNumObjects:      return handles(r, true);
        case GetObjectHandles:   return handles(r, false);
        case GetObjectInfo:      return objectInfo(r);
        case GetObject:          return getObject(r);
        case GetPartialObject:   return getPartial(r);
        case DeleteObject:       return deleteObject(r);
        case MoveObject:         return moveObject(r);
        case SendObjectInfo:     return sendObjectInfo(r);
        case SendObjectPropList: return sendObjectPropList(r);
        case SendObject:         return sendObject(r);
        case GetDevicePropDesc:  return deviceProp(r, true);
        case GetDevicePropValue: return deviceProp(r, false);
        case GetObjectPropsSupported: {
            Out o;
            o.u32_(u32(std::size(kProps)));
            for (u16 p : kProps) o.u16_(p);
            return reply(r, o.b);
        }
        case GetObjectPropDesc:  return propDesc(r);
        case GetObjectPropValue: return propValue(r);
        case SetObjectPropValue: return setPropValue(r);
        case GetObjectPropList:  return propList(r);
        default:
            logLine("mtp: request %04x is not known here", r.code);
            return respond(r, OperationNotSupported);
    }
}

void Responder::closeSession() {
    dropIncoming();
    open_ = false;
    objects_.clear();
    for (Root& x : roots_) x = {};
    nextId_ = 1;
}

// ---- sending and receiving ----

Io Responder::respond(const Request& r, u16 code, std::initializer_list<u32> params) {
    Out o;
    o.u32_(u32(kHeader + 4 * params.size()));
    o.u16_(kResponse);
    o.u16_(code);
    o.u32_(r.id);
    for (u32 p : params) o.u32_(p);
    memcpy(buf_.data(), o.b.data(), o.b.size());
    return t_.write(buf_.data(), u32(o.b.size()));
}

Io Responder::sendData(const Request& r, const std::vector<u8>& data) {
    Out h;
    h.u32_(u32(kHeader + data.size()));
    h.u16_(kData);
    h.u16_(r.code);
    h.u32_(r.id);
    memcpy(buf_.data(), h.b.data(), kHeader);
    size_t fill = kHeader, at = 0;
    const size_t all = kHeader + data.size();
    for (size_t sent = 0; sent < all;) {
        const size_t k = std::min(kBlock - fill, data.size() - at);
        if (k) memcpy(buf_.data() + fill, data.data() + at, k);
        at += k;
        if (const Io io = t_.write(buf_.data(), u32(fill + k)); io != Io::Ok) return io;
        sent += fill + k;
        fill = 0;
    }
    return all % t_.packetSize() ? Io::Ok : t_.write(buf_.data(), 0);
}

Io Responder::reply(const Request& r, const std::vector<u8>& data) {
    const Io io = sendData(r, data);
    return io == Io::Ok ? respond(r, OK) : io;
}

Io Responder::receive(const Request& r, u64 known, const std::function<void(const u8*, size_t)>& to, bool* cut) {
    const u32 packet = t_.packetSize();
    const u64 unknown = ~u64(0);
    u64 total = known == unknown ? unknown : known + kHeader;
    u64 got = 0;
    bool header = false, full = false;
    *cut = false;
    while (!header || got < total) {
        const u64 left = total == unknown ? kBlock : total - got;
        const u32 want = u32(std::min<u64>(kBlock, (left + packet - 1) / packet * packet));
        u32 n = 0;
        if (const Io io = t_.read(buf_.data(), want, &n); io != Io::Ok) return io;
        full = n == want;
        if (!header) {
            if (n == 0) continue;                                     // the empty packet that ended the command
            In in{buf_.data(), n};
            const u32 len = in.get<u32>();
            const u16 type = in.get<u16>(), code = in.get<u16>();
            const u32 id = in.get<u32>();
            if (n < kHeader || type != kData || code != r.code || id != r.id) {
                logLine("mtp: expected data for %04x, got type %u code %04x, %u bytes", r.code, unsigned(type), code, unsigned(n));
                *cut = true;
                return Io::Ok;
            }
            header = true;
            // Beyond 4 GB the length in the header means nothing; then the announced size counts.
            if (known == unknown || known + kHeader <= 0xFFFFFFFE) total = len == 0xFFFFFFFF ? total : len;
            if (n > kHeader) to(buf_.data() + kHeader, n - kHeader);
            got = n;
            if (n == kHeader) { full = true; continue; }              // some PCs send the header by itself
        } else {
            to(buf_.data(), n);
            got += n;
        }
        if (!full) break;
    }
    if (total != unknown && got < total) *cut = true;
    if (full) t_.expectCommand();
    return Io::Ok;
}

Io Responder::receiveSet(const Request& r, std::vector<u8>& set, bool* ok) {
    bool cut = false;
    set.clear();
    const Io io = receive(r, ~u64(0), [&](const u8* d, size_t n) { if (set.size() + n <= 64 * 1024) set.insert(set.end(), d, d + n); }, &cut);
    *ok = !cut;
    return io;
}

void Responder::event(u16 code, u32 param) {
    Out o;
    o.u32_(kHeader + 4);
    o.u16_(kEvent);
    o.u16_(code);
    o.u32_(0);
    o.u32_(param);
    t_.event(o.b.data(), u32(o.b.size()));
}

// ---- about the console ----

Io Responder::deviceInfo(const Request& r) {
    Out o;
    o.u16_(100);
    o.u32_(6);                                   // Microsoft's extension: MTP
    o.u16_(100);
    o.str("microsoft.com: 1.0;");
    o.u16_(0);
    o.codes({GetDeviceInfo, OpenSession, CloseSession, GetStorageIDs, GetStorageInfo, GetNumObjects, GetObjectHandles,
             GetObjectInfo, GetObject, DeleteObject, SendObjectInfo, SendObject, GetDevicePropDesc, GetDevicePropValue,
             MoveObject, GetPartialObject, GetObjectPropsSupported, GetObjectPropDesc, GetObjectPropValue,
             SetObjectPropValue, GetObjectPropList, SendObjectPropList});
    o.codes({ObjectAdded, ObjectRemoved, ObjectInfoChanged, StorageInfoChanged});
    o.codes({kFriendlyName});
    o.codes({});
    o.codes({kFile, kFolder});
    o.str("Nintendo");
    o.str(names_.model);
    o.str(names_.version);
    o.str(names_.serial);
    return reply(r, o.b);
}

Io Responder::deviceProp(const Request& r, bool desc) {
    if (r.p[0] != kFriendlyName) return respond(r, DevicePropNotSupported);
    Out o;
    if (desc) {
        o.u16_(kFriendlyName);
        o.u16_(tStr);
        o.u8_(0);                                // can't be changed from the PC
        o.str(names_.friendly);
    }
    o.str(names_.friendly);
    if (desc) o.u8_(0);
    return reply(r, o.b);
}

int Responder::storeOf(u32 id) const {
    for (u32 i = 0; i < stores_.size(); i++) if (storageId(i) == id) return int(i);
    return -1;
}

Io Responder::storageInfo(const Request& r) {
    const int s = storeOf(r.p[0]);
    if (s < 0) return respond(r, InvalidStorageID);
    u64 total = 0, free = 0;
    if (const Err e = stores_[s]->space(&total, &free); e != Err::Ok) return respond(r, code(e));
    Out o;
    o.u16_(3);                                   // fixed memory
    o.u16_(2);                                   // folders inside folders
    o.u16_(0);                                   // read and write
    o.u64_(total);
    o.u64_(free);
    o.u32_(0xFFFFFFFF);
    o.str(tr(stores_[s]->label().c_str()));
    o.str("");
    return reply(r, o.b);
}

// ---- the list of files the PC knows ----

Responder::Object* Responder::object(u32 id) {
    const auto it = objects_.find(id);
    return it == objects_.end() ? nullptr : &it->second;
}

std::string Responder::path(const Object& o) {
    std::string p = "/" + o.name;
    for (const Object* x = o.parent ? object(o.parent) : nullptr; x; x = x->parent ? object(x->parent) : nullptr) p = "/" + x->name + p;
    return p;
}

std::vector<u32>& Responder::kidsOf(u32 store, u32 parent) {
    Object* p = parent ? object(parent) : nullptr;
    return p ? p->kids : roots_[store].kids;
}

Responder::Object& Responder::add(u32 store, u32 parent, const Entry& e) {
    const u32 id = nextId_++;
    Object& o = objects_[id];
    o.id = id;
    o.parent = parent;
    o.store = store;
    o.name = e.name;
    o.dir = e.dir;
    o.size = e.size;
    kidsOf(store, parent).push_back(id);
    return o;
}

void Responder::forget(u32 id) {
    Object* o = object(id);
    if (!o) return;
    std::erase(kidsOf(o->store, o->parent), id);
    std::vector<u32> todo{id};
    while (!todo.empty()) {
        const u32 x = todo.back();
        todo.pop_back();
        if (Object* p = object(x)) todo.insert(todo.end(), p->kids.begin(), p->kids.end());
        objects_.erase(x);
    }
}

Err Responder::refresh(u32 store, u32 parent, bool tell) {
    std::vector<Entry> now;
    if (const Err e = stores_[store]->list(pathOf(store, parent), now); e != Err::Ok) return e;
    std::unordered_map<std::string_view, const Entry*> byName;
    for (const Entry& e : now) byName.emplace(e.name, &e);
    const std::vector<u32> old = kidsOf(store, parent);
    for (u32 id : old) {
        Object* o = object(id);
        const auto it = o ? byName.find(o->name) : byName.end();
        if (it == byName.end() || it->second->dir != o->dir) {
            forget(id);
            if (tell) event(ObjectRemoved, id);
            continue;
        }
        if (o->size != it->second->size) {
            o->size = it->second->size;
            o->dated = false;
            if (tell) event(ObjectInfoChanged, id);
        }
        byName.erase(it);
    }
    for (const Entry& e : now) {
        const auto it = byName.find(e.name);
        if (it == byName.end() || it->second != &e) continue;
        const u32 id = add(store, parent, e).id;
        if (tell) event(ObjectAdded, id);
    }
    if (Object* p = parent ? object(parent) : nullptr) p->listed = true;
    else roots_[store].listed = true;
    return Err::Ok;
}

void Responder::changed(Store* store, const std::string& dir) {
    for (u32 i = 0; i < stores_.size(); i++) {
        if (stores_[i] != store) continue;
        std::lock_guard g(changesMutex_);
        const auto c = std::make_pair(i, dir);
        if (std::find(changes_.begin(), changes_.end(), c) == changes_.end()) changes_.push_back(c);
    }
    t_.wake();
}

void Responder::sendChanges() {
    std::vector<std::pair<u32, std::string>> todo;
    {
        std::lock_guard g(changesMutex_);
        todo.swap(changes_);
    }
    if (!open_) return;
    for (const auto& [store, dir] : todo) {
        // Find the folder among those the PC has looked into. It will ask by itself about the others.
        u32 at = 0;
        bool ok = roots_[store].listed;
        for (size_t i = 1; ok && i < dir.size();) {
            const size_t end = std::min(dir.find('/', i), dir.size());
            const std::string part = dir.substr(i, end - i);
            ok = false;
            for (u32 id : kidsOf(store, at)) if (Object* o = object(id); o && o->dir && o->name == part) { at = id; ok = o->listed; break; }
            i = end + 1;
        }
        if (ok) refresh(store, at, true);
        event(StorageInfoChanged, storageId(store));
    }
}

Io Responder::handles(const Request& r, bool countOnly) {
    if (r.p[1] != 0 && r.p[1] != kFile && r.p[1] != kFolder) {      // only one kind wanted, and not one we have
        if (countOnly) return respond(r, OK, {0});
        Out o;
        o.u32_(0);
        return reply(r, o.b);
    }
    u32 parent = r.p[2] == kRoot ? 0 : r.p[2];
    std::vector<u32> ids;
    auto collect = [&](u32 store) -> Err {
        if (const Err e = refresh(store, parent, false); e != Err::Ok) return e;
        for (u32 id : kidsOf(store, parent)) {
            Object* o = object(id);
            if (r.p[1] == 0 || (r.p[1] == kFolder) == o->dir) ids.push_back(id);
        }
        return Err::Ok;
    };
    Err e = Err::Ok;
    if (parent) {
        Object* o = object(parent);
        if (!o) return respond(r, InvalidObjectHandle);
        if (!o->dir) return respond(r, InvalidParentObject);
        e = collect(o->store);
    } else if (r.p[0] == kAll) {
        for (u32 i = 0; i < stores_.size() && e == Err::Ok; i++) e = collect(i);
    } else {
        const int s = storeOf(r.p[0]);
        if (s < 0) return respond(r, InvalidStorageID);
        e = collect(u32(s));
    }
    if (e != Err::Ok) return respond(r, code(e));
    if (countOnly) return respond(r, OK, {u32(ids.size())});
    Out o;
    o.b.reserve(4 + 4 * ids.size());
    o.u32_(u32(ids.size()));
    for (u32 id : ids) o.u32_(id);
    return reply(r, o.b);
}

void Responder::loadDate(Object& x) {
    if (x.dated) return;
    x.dated = true;
    x.date = kidsOf(x.store, x.parent).size() > kManyFiles ? "" : stores_[x.store]->date(path(x));
}

Io Responder::objectInfo(const Request& r) {
    Object* x = object(r.p[0]);
    if (!x) return respond(r, InvalidObjectHandle);
    loadDate(*x);
    Out o;
    o.u32_(storageId(x->store));
    o.u16_(x->dir ? kFolder : kFile);
    o.u16_(0);
    o.u32_(x->size > 0xFFFFFFFE ? 0xFFFFFFFF : u32(x->size));
    o.u16_(0);
    for (int i = 0; i < 6; i++) o.u32_(0);       // no preview picture, no picture size
    o.u32_(x->parent);
    o.u16_(x->dir ? 1 : 0);
    o.u32_(0);
    o.u32_(0);
    o.str(x->name);
    o.str("");
    o.str(x->date);
    o.str("");
    return reply(r, o.b);
}

// ---- properties ----

void Responder::putProp(Out& o, Object& x, u16 p) {
    switch (p) {
        case StorageID:        o.u32_(storageId(x.store)); break;
        case ObjectFormat:     o.u16_(x.dir ? kFolder : kFile); break;
        case ProtectionStatus: o.u16_(0); break;
        case ObjectSize:       o.u64_(x.size); break;
        case ObjectFileName:   o.str(x.name); break;
        case DateModified:     loadDate(x); o.str(x.date); break;
        case ParentObject:     o.u32_(x.parent); break;
        case PersistentUID:    o.u128_(u64(x.store + 1) << 32 | x.id); break;
    }
}

Io Responder::propDesc(const Request& r) {
    const u16 p = u16(r.p[0]);
    if (!hasProp(p)) return respond(r, ObjectPropNotSupported);
    Out o;
    o.u16_(p);
    o.u16_(typeOf(p));
    o.u8_(p == ObjectFileName ? 1 : 0);          // only the name can be changed
    switch (typeOf(p)) {
        case tU16:  o.u16_(p == ObjectFormat ? kFile : 0); break;
        case tU32:  o.u32_(0); break;
        case tU64:  o.u64_(0); break;
        case tU128: o.u128_(0); break;
        default:    o.str(""); break;
    }
    o.u32_(0);
    o.u8_(p == DateModified ? 3 : 0);            // 3: a date
    return reply(r, o.b);
}

Io Responder::propValue(const Request& r) {
    Object* x = object(r.p[0]);
    if (!x) return respond(r, InvalidObjectHandle);
    if (!hasProp(u16(r.p[1]))) return respond(r, ObjectPropNotSupported);
    Out o;
    putProp(o, *x, u16(r.p[1]));
    return reply(r, o.b);
}

Io Responder::propList(const Request& r) {
    const u32 format = r.p[1], prop = r.p[2], group = r.p[3], depth = r.p[4];
    if (prop == 0) return respond(r, group ? GroupUnsupported : ParameterNotSupported);
    if (prop != kAll && !hasProp(u16(prop))) return respond(r, ObjectPropNotSupported);
    if (depth > 1) return respond(r, DepthUnsupported);
    std::vector<u32> ids;
    auto want = [&](const Object& o) { return format == 0 || format == u32(o.dir ? kFolder : kFile); };
    if (r.p[0] == kRoot || (r.p[0] == 0 && depth == 0)) {
        for (u32 s = 0; s < stores_.size(); s++) {
            if (const Err e = refresh(s, 0, false); e != Err::Ok) return respond(r, code(e));
            for (u32 id : roots_[s].kids) if (want(*object(id))) ids.push_back(id);
        }
    } else {
        Object* x = object(r.p[0]);
        if (!x) return respond(r, InvalidObjectHandle);
        if (want(*x)) ids.push_back(x->id);
        if (depth == 1 && x->dir) {
            const u32 id = x->id;
            if (const Err e = refresh(x->store, id, false); e != Err::Ok) return respond(r, code(e));
            for (u32 k : object(id)->kids) if (want(*object(k))) ids.push_back(k);
        }
    }
    Out o;
    o.u32_(u32(ids.size() * (prop == kAll ? std::size(kProps) : 1)));
    for (u32 id : ids) {
        Object& x = *object(id);
        for (u16 p : kProps) {
            if (prop != kAll && prop != p) continue;
            o.u32_(id);
            o.u16_(p);
            o.u16_(typeOf(p));
            putProp(o, x, p);
        }
    }
    return reply(r, o.b);
}

// ---- changing things ----

Io Responder::setPropValue(const Request& r) {
    std::vector<u8> set;
    bool ok = false;
    if (const Io io = receiveSet(r, set, &ok); io != Io::Ok) return io;
    Object* x = object(r.p[0]);
    if (!x) return respond(r, InvalidObjectHandle);
    if (r.p[1] != ObjectFileName) return respond(r, hasProp(u16(r.p[1])) ? AccessDenied : ObjectPropNotSupported);
    In in{set.data(), set.size()};
    const std::string name = in.str();
    if (!ok || in.bad || !nameAllowed(name)) return respond(r, InvalidObjectPropValue);
    const std::string from = path(*x);
    const Err e = stores_[x->store]->rename(from, joinPath(parentPath(from), name));
    logLine("mtp: rename %s to %s: %s", from.c_str(), name.c_str(), errText(e));
    if (e == Err::Ok) x->name = name;
    return respond(r, code(e));
}

Io Responder::deleteObject(const Request& r) {
    if (r.p[0] == kAll) return respond(r, AccessDenied);          // "delete everything": never
    Object* x = object(r.p[0]);
    if (!x) return respond(r, InvalidObjectHandle);
    const std::string p = path(*x);
    const Err e = stores_[x->store]->remove(p);
    logLine("mtp: delete %s: %s", p.c_str(), errText(e));
    if (e == Err::Ok || e == Err::NotFound) forget(x->id);
    else x->listed = false;
    return respond(r, e == Err::NotFound ? u16(OK) : code(e));
}

Io Responder::moveObject(const Request& r) {
    Object* x = object(r.p[0]);
    if (!x) return respond(r, InvalidObjectHandle);
    const int s = storeOf(r.p[1]);
    if (s < 0) return respond(r, InvalidStorageID);
    if (u32(s) != x->store) return respond(r, AccessDenied);
    const u32 parent = r.p[2] == kRoot ? 0 : r.p[2];
    if (parent && (!object(parent) || !object(parent)->dir || object(parent)->store != x->store)) return respond(r, InvalidParentObject);
    const std::string from = path(*x), to = joinPath(pathOf(x->store, parent), x->name);
    const Err e = stores_[x->store]->rename(from, to);
    logLine("mtp: move %s to %s: %s", from.c_str(), to.c_str(), errText(e));
    if (e == Err::Ok) {
        std::erase(kidsOf(x->store, x->parent), x->id);
        x->parent = parent;
        kidsOf(x->store, parent).push_back(x->id);
    }
    return respond(r, code(e));
}

// ---- files to the PC ----

Io Responder::getObject(const Request& r) {
    Object* x = object(r.p[0]);
    if (!x) return respond(r, InvalidObjectHandle);
    if (x->dir) return respond(r, InvalidObjectHandle);
    const std::string p = path(*x);
    std::unique_ptr<RawFile> f;
    if (const Err e = stores_[x->store]->open(p, f); e != Err::Ok) return respond(r, code(e));
    const u64 size = f->size();
    const u32 job = hub_.begin(JobKind::ToPC, x->name, parentPath(p), size);
    const u64 all = size + kHeader;
    Out h;
    h.u32_(all > 0xFFFFFFFE ? 0xFFFFFFFF : u32(all));
    h.u16_(kData);
    h.u16_(r.code);
    h.u32_(r.id);

    Io io = Io::Ok;
    Err e = Err::Ok;
    u64 sent = 0;
    if (all <= kBlock) {
        memcpy(buf_.data(), h.b.data(), kHeader);
        while (sent < size) {
            size_t got = 0;
            e = f->read(sent, buf_.data() + kHeader + sent, size_t(size - sent), &got);
            if (e != Err::Ok || !got) break;
            sent += got;
        }
        if (sent == size) io = t_.write(buf_.data(), u32(all));
        else { hub_.state(job, JobState::Failed, errText(Err::Io)); return respond(r, code(Err::Io)); }
    } else {
        ReadAhead ahead(*f, size, kHeader);
        size_t n = 0;
        bool first = true;
        while (u8* d = ahead.next(&n)) {
            if (first) memcpy(d, h.b.data(), kHeader);
            io = t_.write(d, u32(n));
            if (io != Io::Ok) break;
            sent += n - (first ? kHeader : 0);
            first = false;
            hub_.progress(job, sent);
        }
        e = ahead.error();
    }
    if (io == Io::Ok && (sent + kHeader) % t_.packetSize() == 0) io = t_.write(buf_.data(), 0);
    if (io != Io::Ok) {
        hub_.state(job, io == Io::Cancelled ? JobState::Cancelled : JobState::Failed, errText(io == Io::Cancelled ? Err::Cancelled : Err::CutOff));
        return io;
    }
    const bool good = e == Err::Ok && sent == size;
    hub_.progress(job, sent);
    hub_.state(job, good ? JobState::Done : JobState::Failed, good ? "" : errText(Err::Io));
    return respond(r, good ? OK : IncompleteTransfer);
}

Io Responder::getPartial(const Request& r) {
    Object* x = object(r.p[0]);
    if (!x || x->dir) return respond(r, InvalidObjectHandle);
    std::unique_ptr<RawFile> f;
    if (const Err e = stores_[x->store]->open(path(*x), f); e != Err::Ok) return respond(r, code(e));
    const u64 size = f->size(), off = r.p[1];
    const u64 n = off >= size ? 0 : std::min<u64>(r.p[2], size - off);
    Out h;
    h.u32_(u32(std::min<u64>(kHeader + n, 0xFFFFFFFF)));
    h.u16_(kData);
    h.u16_(r.code);
    h.u32_(r.id);
    memcpy(buf_.data(), h.b.data(), kHeader);
    size_t fill = kHeader;
    u64 at = 0;
    do {
        while (fill < kBlock && at < n) {
            size_t got = 0;
            if (f->read(off + at, buf_.data() + fill, size_t(std::min<u64>(kBlock - fill, n - at)), &got) != Err::Ok || !got) break;
            at += got;
            fill += got;
        }
        if (const Io io = t_.write(buf_.data(), u32(fill)); io != Io::Ok) return io;
        if (fill < kBlock) break;
        fill = 0;
    } while (at < n);
    if ((kHeader + at) % t_.packetSize() == 0)
        if (const Io io = t_.write(buf_.data(), 0); io != Io::Ok) return io;
    return respond(r, at == n ? OK : IncompleteTransfer, {u32(at)});
}

// ---- files from the PC ----

void Responder::dropIncoming() {
    if (incoming_.active && incoming_.object) forget(incoming_.object);
    incoming_ = {};
}

Io Responder::sendObjectInfo(const Request& r) {
    std::vector<u8> set;
    bool ok = false;
    if (const Io io = receiveSet(r, set, &ok); io != Io::Ok) return io;
    In in{set.data(), set.size()};
    in.skip(4);
    const u16 format = in.get<u16>();
    in.skip(2);
    const u32 size = in.get<u32>();
    in.skip(2 + 4 * 6 + 4);
    const u16 assoc = in.get<u16>();
    in.skip(8);
    const std::string name = in.str();
    if (!ok || in.bad) return respond(r, InvalidDataset);
    return announce(r, r.p[0], r.p[1], assoc == 1 ? kFolder : format, size, size != 0xFFFFFFFF, name);
}

Io Responder::sendObjectPropList(const Request& r) {
    std::vector<u8> set;
    bool ok = false;
    if (const Io io = receiveSet(r, set, &ok); io != Io::Ok) return io;
    In in{set.data(), set.size()};
    std::string name;
    for (u32 n = in.get<u32>(); n && !in.bad; n--) {
        in.skip(4);
        const u16 prop = in.get<u16>(), type = in.get<u16>();
        if (type == tStr) {
            const std::string v = in.str();
            if (prop == ObjectFileName) name = v;
        } else if (type >= 1 && type <= 10) {
            in.skip(size_t(1) << (type - 1) / 2);              // 1, 2, 4, 8 or 16 bytes
        } else if (type >= 0x4001 && type <= 0x400A) {
            const u32 count = in.get<u32>();
            in.skip(size_t(count) << ((type - 0x4001) / 2));
        } else {
            in.bad = true;
        }
    }
    if (!ok || in.bad) return respond(r, InvalidDataset);
    return announce(r, r.p[0], r.p[1], u16(r.p[2]), u64(r.p[3]) << 32 | r.p[4], true, name);
}

Io Responder::announce(const Request& r, u32 storage, u32 parent, u16 format, u64 size, bool known, const std::string& name) {
    dropIncoming();
    int s = storage == 0 ? 0 : storeOf(storage);
    if (parent == kRoot) parent = 0;
    if (parent) {
        Object* p = object(parent);
        if (!p || !p->dir) return respond(r, InvalidParentObject);
        s = int(p->store);
    }
    if (s < 0) return respond(r, InvalidStorageID);
    if (!nameAllowed(name)) return respond(r, InvalidObjectPropValue);
    const std::string p = joinPath(pathOf(u32(s), parent), name);

    if (format == kFolder) {
        const Err e = stores_[s]->mkdir(p);
        logLine("mtp: new folder %s: %s", p.c_str(), errText(e));
        // The folder may be there already because the PC's list is old. Then use it.
        Entry there;
        if (e != Err::Ok && !(e == Err::Exists && stores_[s]->stat(p, there) == Err::Ok && there.dir)) return respond(r, code(e));
        u32 id = 0;
        for (u32 k : kidsOf(u32(s), parent)) if (lower(object(k)->name) == lower(name)) id = k;
        if (!id) id = add(u32(s), parent, {name, true, 0}).id;
        return respond(r, OK, {storageId(u32(s)), parent, id});
    }

    std::unique_ptr<Sink> sink;
    const Err e = stores_[s]->create(p, size, known, sink);
    if (e != Err::Ok) {
        logLine("mtp: %s (%llu bytes) refused: %s", p.c_str(), (unsigned long long)size, errText(e));
        // Windows only shows a general error, so say here what is wrong.
        const u32 job = hub_.begin(stores_[s]->kind(), name, parentPath(p), size, known);
        hub_.state(job, JobState::Failed, errText(e));
        return respond(r, code(e));
    }
    incoming_.sink = std::move(sink);
    incoming_.store = u32(s);
    incoming_.parent = parent;
    incoming_.name = name;
    incoming_.size = size;
    incoming_.known = known;
    incoming_.active = true;
    incoming_.object = add(u32(s), parent, {name, false, known ? size : 0}).id;
    return respond(r, OK, {storageId(u32(s)), parent, incoming_.object});
}

Io Responder::sendObject(const Request& r) {
    if (!incoming_.active) {
        bool cut = false;                         // take the data all the same, or the next request can't be read
        if (const Io io = receive(r, ~u64(0), [](const u8*, size_t) {}, &cut); io != Io::Ok) return io;
        return respond(r, NoValidObjectInfo);
    }
    Incoming in = std::move(incoming_);
    incoming_ = {};
    const std::string dir = pathOf(in.store, in.parent);
    const u32 job = hub_.begin(stores_[in.store]->kind(), in.name, dir, in.size, in.known);
    Err e = Err::Ok;
    u64 got = 0;
    bool cut = false;
    std::unique_ptr<WriteBehind> behind;
    if (!in.known || in.size > WriteBehind::kPiece) behind = std::make_unique<WriteBehind>(*in.sink);
    const Io io = receive(r, in.known ? in.size : ~u64(0), [&](const u8* d, size_t n) {
        got += n;
        if (e != Err::Ok) return;                 // failed already: read on, so that the PC stays in step
        e = behind ? behind->push(d, n) : in.sink->write(d, n);
        if (e != Err::Ok) hub_.state(job, JobState::Finishing, std::string(errText(e)) + ". Waiting for the PC to stop sending.");
        else hub_.progress(job, got);
    }, &cut);
    if (behind) {
        if (io == Io::Ok && e == Err::Ok && !cut) {
            hub_.state(job, JobState::Finishing);
            e = behind->drain();
        }
        behind.reset();
    }
    if (io != Io::Ok || cut) e = io == Io::Cancelled ? Err::Cancelled : Err::CutOff;
    if (e == Err::Ok) {
        hub_.state(job, JobState::Finishing);
        e = in.sink->finish();
    }
    std::string note = in.sink->note();
    if (const std::string t = in.sink->title(); !t.empty()) hub_.rename(job, t);
    logLine("mtp: received %s/%s, %llu bytes: %s %s", dir == "/" ? "" : dir.c_str(), in.name.c_str(), (unsigned long long)got, errText(e), note.c_str());
    if (e == Err::Ok) {
        if (Object* o = object(in.object)) o->size = got;
        hub_.state(job, in.sink->after(), note);
        in.sink->ended(job);
    } else {
        forget(in.object);
        hub_.state(job, e == Err::Cancelled ? JobState::Cancelled : JobState::Failed, note.empty() ? errText(e) : note);
    }
    in.sink.reset();                              // removes what is unfinished
    if (io != Io::Ok) return io;
    return respond(r, cut ? u16(IncompleteTransfer) : code(e));
}

}  // namespace nxd
