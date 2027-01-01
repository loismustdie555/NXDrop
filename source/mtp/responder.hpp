// NXDrop: answers the PC. One thread runs run(); the PC asks, we answer, one thing at a time.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/store.hpp"
#include "core/worker.hpp"
#include "mtp/ptp.hpp"
#include "mtp/transport.hpp"
#include <unordered_map>

namespace nxd {

struct DeviceNames { std::string model, friendly, version, serial; };

class Responder {
public:
    Responder(Transport& t, std::vector<Store*> stores, Hub& hub, DeviceNames names);
    void run();                                             // until Transport::stop()
    // Something in this folder was changed on the console itself: tell the PC. From any thread.
    void changed(Store* store, const std::string& dir);

private:
    struct Object {
        u32 id = 0, parent = 0;                             // parent 0: lies directly on the drive
        u32 store = 0;                                      // index in stores_
        std::string name;
        bool dir = false, listed = false, dated = false;
        u64 size = 0;
        std::string date;
        std::vector<u32> kids;                              // only if listed
    };
    struct Root { bool listed = false; std::vector<u32> kids; };
    struct Request { u16 code = 0; u32 id = 0; u32 p[5] = {}; };
    struct Incoming {                                       // announced by SendObjectInfo, filled by SendObject
        std::unique_ptr<Sink> sink;
        u32 store = 0, parent = 0, object = 0;
        std::string name;
        u64 size = 0;
        bool known = false, active = false;
    };

    Io handle(const Request& r);
    Io respond(const Request& r, u16 code, std::initializer_list<u32> params = {});
    Io sendData(const Request& r, const std::vector<u8>& data);
    Io reply(const Request& r, const std::vector<u8>& data);      // data, then OK
    // Receives a data phase. known: bytes to expect, ~0 if not known. cut: it ended too early.
    Io receive(const Request& r, u64 known, const std::function<void(const u8*, size_t)>& to, bool* cut);
    Io receiveSet(const Request& r, std::vector<u8>& set, bool* ok);

    Io deviceInfo(const Request& r);
    Io storageInfo(const Request& r);
    Io handles(const Request& r, bool countOnly);
    Io objectInfo(const Request& r);
    Io getObject(const Request& r);
    Io getPartial(const Request& r);
    Io deleteObject(const Request& r);
    Io moveObject(const Request& r);
    Io sendObjectInfo(const Request& r);
    Io sendObjectPropList(const Request& r);
    Io announce(const Request& r, u32 storage, u32 parent, u16 format, u64 size, bool known, const std::string& name);
    Io sendObject(const Request& r);
    Io propDesc(const Request& r);
    Io propValue(const Request& r);
    Io setPropValue(const Request& r);
    Io propList(const Request& r);
    Io deviceProp(const Request& r, bool desc);

    void closeSession();
    void dropIncoming();                                    // the announced file never came
    void sendChanges();
    void event(u16 code, u32 param);

    int storeOf(u32 storageId) const;                       // -1: no such drive
    u32 storageId(u32 store) const { return (store + 1) << 16 | 1; }
    Object* object(u32 id);
    std::string path(const Object& o);
    std::string pathOf(u32 store, u32 parent) { Object* o = parent ? object(parent) : nullptr; return o ? path(*o) : store < stores_.size() ? "/" : ""; }
    std::vector<u32>& kidsOf(u32 store, u32 parent);
    Err refresh(u32 store, u32 parent, bool tell);          // reads a folder and brings our list up to date
    Object& add(u32 store, u32 parent, const Entry& e);
    void forget(u32 id);                                    // with everything below it
    void putProp(ptp::Out& o, Object& x, u16 prop);
    void loadDate(Object& x);
    static u16 code(Err e);

    Transport& t_;
    std::vector<Store*> stores_;
    Hub& hub_;
    DeviceNames names_;
    AlignedBuffer buf_{kBlock};
    std::unordered_map<u32, Object> objects_;
    std::vector<Root> roots_;
    u32 nextId_ = 1;
    bool open_ = false;
    Incoming incoming_;
    std::mutex changesMutex_;
    std::vector<std::pair<u32, std::string>> changes_;
};

}  // namespace nxd
