// NXDrop. Which services are asked for what is documented on switchbrew.org; the order of the steps follows Atmosphere's ncm.
// SPDX-License-Identifier: GPL-2.0-only
#include "platform/switch/titles.hpp"
#include "core/log.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <switch.h>
#include <sys/stat.h>

namespace nxd {

namespace {

constexpr const char* kList = "sdmc:/switch/NXDrop/unfinished.bin";
bool g_ncm = false, g_ns = false, g_es = false;
Service g_app, g_es_service;

// Unfinished parts stay on the card if the battery runs out in the middle. So their numbers are written down,
// and the next start removes them.
struct Unfinished { u8 storage; NcmPlaceHolderId id; };
std::mutex g_list_mutex;
std::vector<Unfinished> g_list;

void saveList() {
    if (g_list.empty()) { remove(kList); return; }
    if (FILE* f = fopen(kList, "wb")) { fwrite(g_list.data(), sizeof(Unfinished), g_list.size(), f); fclose(f); }
}
void remember(u8 storage, const NcmPlaceHolderId& id) { std::lock_guard g(g_list_mutex); g_list.push_back({storage, id}); saveList(); }
void unremember(const NcmPlaceHolderId& id) {
    std::lock_guard g(g_list_mutex);
    std::erase_if(g_list, [&](const Unfinished& u) { return !memcmp(&u.id, &id, sizeof id); });
    saveList();
}

// The key for the start of every part. Each console calculates it itself from two public numbers (the same ones as in
// Atmosphere's fssrv_nca_crypto_configuration.cpp); without a console they are worth nothing. It is never written anywhere.
Result headKey(const u8** out) {
    static std::mutex m;
    static u8 key[32];
    static bool have = false;
    static const u8 kek[16] = {0x1F, 0x12, 0x91, 0x3A, 0x4A, 0xCB, 0xF0, 0x0D, 0x4C, 0xDE, 0x3A, 0xF6, 0xD5, 0x23, 0x88, 0x2A};
    static const u8 source[2][16] = {{0x5A, 0x3E, 0xD8, 0x4F, 0xDE, 0xC0, 0xD8, 0x26, 0x31, 0xF7, 0xE2, 0x5D, 0x19, 0x7B, 0xF5, 0xD0},
                                     {0x1C, 0x9B, 0x7B, 0xFA, 0xF6, 0x28, 0x18, 0x3D, 0x71, 0xF6, 0x4D, 0x73, 0xF1, 0x50, 0xB9, 0xD2}};
    std::lock_guard g(m);
    *out = key;
    if (have) return 0;
    Result rc = splCryptoInitialize();
    if (R_FAILED(rc)) return rc;
    u8 sealed[16];
    rc = splCryptoGenerateAesKek(kek, 0, 0, sealed);
    for (int i = 0; i < 2 && R_SUCCEEDED(rc); i++) rc = splCryptoGenerateAesKey(sealed, source[i], key + i * 16);
    splCryptoExit();
    have = R_SUCCEEDED(rc);
    return rc;
}

class SwitchTarget : public Target {
public:
    bool open(NcmStorageId s) {
        storage_ = s;
        if (R_FAILED(rc_ = ncmOpenContentStorage(&cs_, s))) return false;
        csOpen_ = true;
        if (R_FAILED(rc_ = ncmOpenContentMetaDatabase(&db_, s))) return false;
        dbOpen_ = true;
        return true;
    }
    ~SwitchTarget() override {
        while (!ids_.empty()) dropPart(ids_.begin()->first);
        if (dbOpen_) ncmContentMetaDatabaseClose(&db_);
        if (csOpen_) ncmContentStorageClose(&cs_);
    }
    std::string storageName() override { return storage_ == NcmStorageId_SdCard ? "SD Card" : "System Memory"; }
    Err space(u64* total, u64* free) override {
        s64 t = 0, f = 0;
        if (Err e = check(ncmContentStorageGetTotalSpaceSize(&cs_, &t)); e != Err::Ok) return e;
        const Err e = check(ncmContentStorageGetFreeSpaceSize(&cs_, &f));
        *total = u64(t);
        *free = u64(f);
        return e;
    }
    u32 systemVersion() override { return hosversionGet() & 0xFFFFFF; }
    Err createPart(const ContentId& id, u64 size) override {
        dropPart(id);
        NcmPlaceHolderId p;
        if (Err e = check(ncmContentStorageGeneratePlaceHolderId(&cs_, &p)); e != Err::Ok) return e;
        remember(u8(storage_), p);
        const Err e = check(ncmContentStorageCreatePlaceHolder(&cs_, nid(id), &p, s64(size)));
        if (e == Err::Ok) ids_[id] = p;
        else unremember(p);
        return e;
    }
    Err writePart(const ContentId& id, u64 off, const void* d, size_t n) override { return check(ncmContentStorageWritePlaceHolder(&cs_, &ids_.at(id), off, d, n)); }
    void dropPart(const ContentId& id) override {
        const auto it = ids_.find(id);
        if (it == ids_.end()) return;
        ncmContentStorageDeletePlaceHolder(&cs_, &it->second);
        unremember(it->second);
        ids_.erase(it);
    }
    Err unmarkCard(u8* head) override {
        const u8* key;
        if (Err e = check(headKey(&key)); e != Err::Ok) return e;
        return setCardMark(head, key, 0) ? Err::Ok : Err::Damaged;
    }
    bool refusedChanged() override { return R_MODULE(rc_) == 2 && (R_DESCRIPTION(rc_) == 4518 || R_DESCRIPTION(rc_) == 4519); }   // the signature
    Err readMeta(const ContentId& id, std::vector<u8>& out) override {
        FsFileSystem fs;
        if (Err e = mount(id, 0, FsFileSystemType_ContentMeta, &fs); e != Err::Ok) return e;
        const Err e = readFirst(fs, ".cnmt", out);
        fsFsClose(&fs);
        return e;
    }
    Err readControl(const ContentId& id, u64 program, std::vector<u8>& nacp, std::vector<u8>& icon) override {
        FsFileSystem fs;
        Err e = mount(id, program, FsFileSystemType_ContentControl, &fs);
        if (e != Err::Ok) e = mount(id, program & ~u64(0xFFF), FsFileSystemType_ContentControl, &fs);   // an update names its game
        if (e != Err::Ok) return e;
        e = readFile(fs, "/control.nacp", nacp);
        if (e == Err::Ok && readFile(fs, "/icon_AmericanEnglish.dat", icon) != Err::Ok) readFirst(fs, ".dat", icon);
        fsFsClose(&fs);
        return e;
    }
    Err installedVersion(const MetaKey& k, bool* there, u32* version) override {
        *there = false;
        *version = 0;
        for (const NcmStorageId s : {NcmStorageId_SdCard, NcmStorageId_BuiltInUser})
            for (const NcmContentMetaKey& x : keys(s, k)) { *there = true; *version = std::max(*version, x.version); }
        return Err::Ok;
    }
    Err importTicket(const std::vector<u8>& t, const std::vector<u8>& c) override {
        if (!g_es) return check(MAKERESULT(Module_Libnx, LibnxError_NotInitialized));
        return check(serviceDispatch(&g_es_service, 1,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers = { { t.data(), t.size() }, { c.data(), c.size() } }));
    }
    Err commitPart(const ContentId& id) override {
        const auto it = ids_.find(id);
        if (it == ids_.end()) return Err::NotFound;
        bool has = false;
        if (R_SUCCEEDED(ncmContentStorageHas(&cs_, &has, nid(id))) && has) ncmContentStorageDelete(&cs_, nid(id));
        const Err e = check(ncmContentStorageRegister(&cs_, nid(id), &it->second));
        if (e == Err::Ok) { unremember(it->second); ids_.erase(it); }
        return e;
    }
    Err putRecord(const MetaKey& k, const std::vector<u8>& r) override {
        const NcmContentMetaKey key = nkey(k);
        if (Err e = check(ncmContentMetaDatabaseSet(&db_, &key, r.data(), r.size())); e != Err::Ok) return e;
        return check(ncmContentMetaDatabaseCommit(&db_));
    }
    Err showOnHome(u64 app, const MetaKey& k) override {
        if (!g_ns) return check(MAKERESULT(Module_Libnx, LibnxError_NotInitialized));
        struct { NcmContentMetaKey key; u8 storage; u8 pad[7]; } record = { nkey(k), u8(storage_), {} };
        static_assert(sizeof record == 0x18);
        const struct { u8 event; u8 pad[7]; u64 app; } in = { 3, {}, app };      // 3: installed
        const Err e = check(serviceDispatchIn(&g_app, 16, in,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
            .buffers = { { &record, sizeof record } }));
        serviceDispatchIn(&g_app, 404, app);                                      // forget the old name and icon
        return e;
    }
    void removeOlder(const MetaKey& k, const std::vector<ContentId>& keep) override {
        for (const NcmStorageId s : {NcmStorageId_SdCard, NcmStorageId_BuiltInUser}) {
            const std::vector<NcmContentMetaKey> all = keys(s, k);
            if (all.empty()) continue;
            NcmContentStorage cs;
            NcmContentMetaDatabase db;
            if (R_FAILED(ncmOpenContentStorage(&cs, s))) continue;
            if (R_FAILED(ncmOpenContentMetaDatabase(&db, s))) { ncmContentStorageClose(&cs); continue; }
            for (const NcmContentMetaKey& x : all) {
                if (s == storage_ && x.version == k.version) continue;            // the one just installed
                std::vector<NcmContentInfo> parts(512);
                s32 n = 0;
                if (R_FAILED(ncmContentMetaDatabaseListContentInfo(&db, &n, parts.data(), s32(parts.size()), &x, 0))) continue;
                for (s32 i = 0; i < n; i++) {
                    ContentId id;
                    memcpy(id.data(), parts[i].content_id.c, 16);
                    if (s == storage_ && std::find(keep.begin(), keep.end(), id) != keep.end()) continue;
                    ncmContentStorageDelete(&cs, &parts[i].content_id);
                }
                ncmContentMetaDatabaseRemove(&db, &x);
                logLine("install: removed older %016lx version %u", x.id, x.version);
            }
            ncmContentMetaDatabaseCommit(&db);
            ncmContentMetaDatabaseClose(&db);
            ncmContentStorageClose(&cs);
        }
    }
    std::string nameOf(u64 app) override {
        if (!g_ns) return {};
        auto d = std::make_unique<NsApplicationControlData>();
        u64 n = 0;
        if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, app, d.get(), sizeof *d, &n)) || n < sizeof(NacpStruct)) return {};
        const u8* p = reinterpret_cast<const u8*>(&d->nacp);
        TitleInfo t;
        return parseControl(std::vector<u8>(p, p + sizeof(NacpStruct)), t) ? t.name : "";
    }
    std::string lastError() override {
        char b[16];
        snprintf(b, sizeof b, "2%03u-%04u", unsigned(R_MODULE(rc_)), unsigned(R_DESCRIPTION(rc_)));
        return b;
    }

private:
    static const NcmContentId* nid(const ContentId& id) { return reinterpret_cast<const NcmContentId*>(id.data()); }
    static NcmContentMetaKey nkey(const MetaKey& k) { NcmContentMetaKey r; static_assert(sizeof r == sizeof k); memcpy(&r, &k, sizeof r); return r; }
    Err check(Result rc) {
        if (R_SUCCEEDED(rc)) return Err::Ok;
        rc_ = rc;
        const u32 d = R_DESCRIPTION(rc);
        if ((R_MODULE(rc) == 2 && d >= 30 && d <= 45) || (R_MODULE(rc) == 5 && d == 200)) return Err::Full;
        return Err::Io;
    }
    std::vector<NcmContentMetaKey> keys(NcmStorageId s, const MetaKey& k) {
        std::vector<NcmContentMetaKey> r;
        NcmContentMetaDatabase db;
        if (R_FAILED(ncmOpenContentMetaDatabase(&db, s))) return r;
        r.resize(16);
        s32 total = 0, n = 0;
        if (R_FAILED(ncmContentMetaDatabaseList(&db, &total, &n, r.data(), s32(r.size()), NcmContentMetaType(k.type), 0, k.id, k.id, NcmContentInstallType_Full))) n = 0;
        ncmContentMetaDatabaseClose(&db);
        r.resize(size_t(std::clamp<s32>(n, 0, 16)));
        std::erase_if(r, [&](const NcmContentMetaKey& x) { return x.id != k.id || x.type != k.type; });
        return r;
    }
    Err mount(const ContentId& id, u64 program, FsFileSystemType type, FsFileSystem* out) {
        char path[FS_MAX_PATH] = {};
        ncmContentStorageFlushPlaceHolder(&cs_);
        if (Err e = check(ncmContentStorageGetPlaceHolderPath(&cs_, path, sizeof path, &ids_.at(id))); e != Err::Ok) return e;
        return check(fsOpenFileSystemWithId(out, program, type, path, FsContentAttributes_All));
    }
    Err readFile(FsFileSystem& fs, const char* name, std::vector<u8>& out) {
        char path[FS_MAX_PATH] = {};
        strncpy(path, name, sizeof path - 1);
        FsFile f;
        if (Err e = check(fsFsOpenFile(&fs, path, FsOpenMode_Read, &f)); e != Err::Ok) return e;
        s64 size = 0;
        u64 got = 0;
        Err e = check(fsFileGetSize(&f, &size));
        if (e == Err::Ok && size > 16 * 1024 * 1024) e = Err::Damaged;
        if (e == Err::Ok) {
            out.resize(size_t(size));
            e = check(fsFileRead(&f, 0, out.data(), out.size(), FsReadOption_None, &got));
            if (e == Err::Ok && got != out.size()) e = Err::Damaged;
        }
        fsFileClose(&f);
        return e;
    }
    Err readFirst(FsFileSystem& fs, const char* ending, std::vector<u8>& out) {
        char root[FS_MAX_PATH] = "/";
        FsDir d;
        if (Err e = check(fsFsOpenDirectory(&fs, root, FsDirOpenMode_ReadFiles, &d)); e != Err::Ok) return e;
        std::string name;
        std::vector<FsDirectoryEntry> x(1);
        for (s64 n = 1; name.empty() && R_SUCCEEDED(fsDirRead(&d, &n, 1, x.data())) && n == 1;)
            if (const std::string s = x[0].name; s.ends_with(ending)) name = "/" + s;
        fsDirClose(&d);
        return name.empty() ? Err::Damaged : readFile(fs, name.c_str(), out);
    }

    NcmStorageId storage_ = NcmStorageId_None;
    NcmContentStorage cs_ = {};
    NcmContentMetaDatabase db_ = {};
    bool csOpen_ = false, dbOpen_ = false;
    Result rc_ = 0;
    std::map<ContentId, NcmPlaceHolderId> ids_;
};

// The card in the slot. It gets a new handle each time one is put in.
bool cardHandle(FsGameCardHandle* out) {
    static std::mutex m;
    static FsDeviceOperator op;
    static bool open = false;
    std::lock_guard g(m);
    if (!open) open = R_SUCCEEDED(fsOpenDeviceOperator(&op));
    bool in = false;
    return open && R_SUCCEEDED(fsDeviceOperatorIsGameCardInserted(&op, &in)) && in && R_SUCCEEDED(fsDeviceOperatorGetGameCardHandle(&op, out));
}

// Reads the lists of both storages and of the game card, and the parts themselves. Nothing here can change anything.
class SwitchShelf : public Shelf {
public:
    ~SwitchShelf() override { for (Place& p : places_) { if (p.db) ncmContentMetaDatabaseClose(&p.meta); if (p.cs) ncmContentStorageClose(&p.parts); } }
    void open() {
        for (Place& p : places_) {
            p.cs = check(ncmOpenContentStorage(&p.parts, p.id)) == Err::Ok;
            p.db = p.cs && check(ncmOpenContentMetaDatabase(&p.meta, p.id)) == Err::Ok;
        }
    }
    Err titles(std::vector<Owned>& out) override {
        bool any = false;
        for (Place& p : places_) {
            if (!p.db) continue;
            std::vector<NcmApplicationContentMetaKey> keys(512);
            s32 total = 0, n = 0;
            for (;;) {
                if (check(ncmContentMetaDatabaseListApplication(&p.meta, &total, &n, keys.data(), s32(keys.size()), NcmContentMetaType_Unknown)) != Err::Ok) { n = -1; break; }
                if (total <= s32(keys.size())) break;
                keys.resize(size_t(total) + 64);
            }
            if (n < 0) continue;
            any = true;
            for (s32 i = 0; i < n; i++) {
                const NcmContentMetaKey& k = keys[size_t(i)].key;
                if (k.type != kApplication && k.type != kPatch && k.type != kAddOn && k.type != kDataPatch) continue;
                Owned t;
                memcpy(static_cast<void*>(&t.key), &k, sizeof t.key);
                t.application = keys[size_t(i)].application_id;
                t.storage = u8(p.id);
                t.onCard = p.id == NcmStorageId_GameCard;
                std::vector<NcmContentInfo> parts(256);
                for (s32 got = 0, at = 0; check(ncmContentMetaDatabaseListContentInfo(&p.meta, &got, parts.data(), s32(parts.size()), &k, at)) == Err::Ok && got > 0; at += got) {
                    for (s32 j = 0; j < got; j++) { ContentInfo c; static_assert(sizeof c == sizeof(NcmContentInfo)); memcpy(static_cast<void*>(&c), &parts[size_t(j)], sizeof c); t.parts.push_back(c); }
                    if (got < s32(parts.size())) break;
                }
                out.push_back(std::move(t));
            }
        }
        return any ? Err::Ok : Err::Io;
    }
    bool describe(u64 app, std::string* name, std::string* version, std::vector<u8>* icon) override {
        std::vector<u8> nacp;
        TitleInfo t;
        if (!titleData(app, name, icon, &nacp) || !parseControl(nacp, t)) return false;
        *version = t.version;
        return true;
    }
    Err read(const Owned& t, const ContentId& id, u64 off, void* d, size_t n) override {
        for (Place& p : places_) if (p.cs && u8(p.id) == t.storage) return check(ncmContentStorageReadContentIdFile(&p.parts, d, n, reinterpret_cast<const NcmContentId*>(id.data()), s64(off)));
        return Err::NotFound;
    }
    Err headOf(const u8* head, LicenceId& id, bool& cardMark) override {
        const u8* key;
        if (Err e = check(headKey(&key)); e != Err::Ok) return e;
        u8 b[0x200];
        if (!openHead(head, key, b)) return Err::Damaged;
        memcpy(id.data(), b + 0x30, 16);
        cardMark = b[4] == 1;
        return Err::Ok;
    }
    Err markCard(u8* head) override {
        const u8* key;
        if (Err e = check(headKey(&key)); e != Err::Ok) return e;
        return setCardMark(head, key, 1) ? Err::Ok : Err::Damaged;
    }
    // Since 5.0.0 the service gives out only tickets that are the same on every console. That is enough, and all NXDrop asks for.
    Err licence(const LicenceId& id, std::vector<u8>& ticket, std::vector<u8>& cert) override {
        if (!g_es) return check(MAKERESULT(Module_Libnx, LibnxError_NotInitialized));
        ticket.assign(0x1000, 0);
        cert.assign(0x4000, 0);
        struct { u64 ticket, cert; } sizes;
        rc_ = serviceDispatchInOut(&g_es_service, 23, id, sizes,
            .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out, SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
            .buffers = { { ticket.data(), ticket.size() }, { cert.data(), cert.size() } });
        if (R_FAILED(rc_)) {                                                             // 145: the service itself says no
            const Err e = R_MODULE(rc_) == 145 ? Err::NotFound : Err::Io;
            return licenceOnCard(id, ticket, cert) ? Err::Ok : e;
        }
        if (!commonTicket(ticket, id)) return Err::NotFound;
        ticket.resize(ticketSize(ticket));
        cert.resize(certSize(cert));
        return cert.empty() ? Err::Io : Err::Ok;
    }
    std::string lastError() override {
        char b[16];
        snprintf(b, sizeof b, "2%03u-%04u", unsigned(R_MODULE(rc_)), unsigned(R_DESCRIPTION(rc_)));
        return b;
    }
private:
    Err check(Result rc) { if (R_SUCCEEDED(rc)) return Err::Ok; rc_ = rc; return Err::Io; }
    // Some cards carry the ticket of a title beside its parts.
    bool licenceOnCard(const LicenceId& id, std::vector<u8>& ticket, std::vector<u8>& cert) {
        FsGameCardHandle h;
        FsFileSystem fs;
        if (!cardHandle(&h) || R_FAILED(fsOpenGameCardFileSystem(&fs, &h, FsGameCardPartition_Secure))) return false;
        std::string name = "/";
        char b[3];
        for (u8 x : id) { snprintf(b, sizeof b, "%02x", x); name += b; }
        auto get = [&](const std::string& n, std::vector<u8>& d) {
            char path[FS_MAX_PATH] = {};
            strncpy(path, n.c_str(), sizeof path - 1);
            FsFile f;
            if (R_FAILED(fsFsOpenFile(&fs, path, FsOpenMode_Read, &f))) return false;
            s64 size = 0;
            u64 got = 0;
            bool ok = R_SUCCEEDED(fsFileGetSize(&f, &size)) && size > 0 && size <= 0x10000;
            if (ok) { d.assign(size_t(size), 0); ok = R_SUCCEEDED(fsFileRead(&f, 0, d.data(), d.size(), FsReadOption_None, &got)) && got == d.size(); }
            fsFileClose(&f);
            return ok;
        };
        const bool ok = get(name + ".tik", ticket) && get(name + ".cert", cert) && commonTicket(ticket, id) && certSize(cert);
        fsFsClose(&fs);
        return ok;
    }
    struct Place { NcmStorageId id; NcmContentStorage parts{}; NcmContentMetaDatabase meta{}; bool cs = false, db = false; };
    Place places_[3] = {{NcmStorageId_SdCard}, {NcmStorageId_BuiltInUser}, {NcmStorageId_GameCard}};      // the card only opens while one is in
    Result rc_ = 0;
};

}  // namespace

// The second 0x200 bytes: "NCA3", then the mark (1 = game card, 0 = download).
bool openHead(const u8* head, const u8 key[32], u8 b[0x200]) {
    Aes128XtsContext c;
    aes128XtsContextCreate(&c, key, key + 16, false);
    aes128XtsContextResetSector(&c, 1, true);
    aes128XtsDecrypt(&c, b, head + 0x200, 0x200);
    return memcmp(b, "NCA3", 4) == 0 && b[4] <= 1;
}
bool setCardMark(u8* head, const u8 key[32], u8 mark) {
    u8 b[0x200];
    if (!openHead(head, key, b)) return false;
    if (b[4] == mark) return true;
    b[4] = mark;
    Aes128XtsContext c;
    aes128XtsContextCreate(&c, key, key + 16, true);
    aes128XtsContextResetSector(&c, 1, true);
    aes128XtsEncrypt(&c, head + 0x200, b, sizeof b);
    return true;
}

#ifdef NXD_EMULATOR
// Are the processor's own instructions used in the right way? Samples: tests/nsz_test.py build/unpack FOLDER.
static void selfTest() {
    const std::string dir = "sdmc:/selftest/";
    auto load = [&](const std::string& n) { std::vector<u8> d; if (FILE* f = fopen((dir + n).c_str(), "rb")) { d.resize(32 * 1024 * 1024); d.resize(fread(d.data(), 1, d.size(), f)); fclose(f); } return d; };
    const std::vector<u8> card = load("card.bin");
    if (card.size() == 32 + 0x800) {
        std::vector<u8> h(card.begin() + 32, card.begin() + 32 + 0x400);
        const bool ok = setCardMark(h.data(), card.data(), 0);
        logLine("selftest: card mark %s", ok && !memcmp(h.data(), card.data() + 32 + 0x400, 0x400) ? "good" : "WRONG");
        const bool back = setCardMark(h.data(), card.data(), 1);
        logLine("selftest: card mark and back %s", back && !memcmp(h.data(), card.data() + 32, 0x400) ? "good" : "WRONG");
        h[0x200] ^= 1;
        logLine("selftest: not a part %s", setCardMark(h.data(), card.data(), 0) ? "WRONG" : "good");
    }
    for (const char* n : {"solid5so.ncz", "solid11so.ncz", "blocks214.ncz", "blocks216.ncz", "blocks220.ncz"}) {
        const std::vector<u8> d = load(n);
        if (d.size() < 41) continue;
        Sha256 sum;
        u64 told = 0, size = 0, want;
        memcpy(&want, d.data() + 32, 8);
        NczReader r([&](u64 s) { told = s; return Err::Ok; }, [&](const u8* p, size_t k) { sum.update(p, k); size += k; return Err::Ok; });
        Err e = Err::Ok;
        for (size_t at = 40; at < d.size() && e == Err::Ok; at += 1234567) e = r.feed(d.data() + at, std::min<size_t>(1234567, d.size() - at));
        if (e == Err::Ok) e = r.finish();
        u8 h[32];
        sum.finish(h);
        logLine("selftest: %s %s, %lu bytes %s", n, e == Err::Ok && told == want && size == want && !memcmp(h, d.data(), 32) ? "good" : "WRONG", size, r.why().c_str());
    }
}
#endif

bool titleData(u64 app, std::string* name, std::vector<u8>* icon, std::vector<u8>* nacp) {
    if (!g_ns) return false;
    auto d = std::make_unique<NsApplicationControlData>();
    u64 n = 0;
    if (R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage, app, d.get(), sizeof *d, &n)) || n < sizeof(NacpStruct)) return false;
    const u8* p = reinterpret_cast<const u8*>(&d->nacp);
    const std::vector<u8> text(p, p + sizeof(NacpStruct));
    TitleInfo t;
    parseControl(text, t);
    if (name) *name = t.name;
    if (nacp) *nacp = text;
    if (icon && n > sizeof(NacpStruct)) icon->assign(d->icon, d->icon + std::min<size_t>(n - sizeof(NacpStruct), sizeof d->icon));
    return true;
}

void titlesInit() {
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/NXDrop", 0777);
#ifdef NXD_EMULATOR
    selfTest();
    return;
#endif
    Result rc = ncmInitialize();
    g_ncm = R_SUCCEEDED(rc);
    if (!g_ncm) logLine("ncm: %x", rc);
    rc = nsInitialize();
    if (R_SUCCEEDED(rc)) {
        rc = nsGetApplicationManagerInterface(&g_app);
        if (R_SUCCEEDED(rc)) g_ns = true;
        else nsExit();
    }
    if (!g_ns) logLine("ns: %x", rc);
    rc = smGetService(&g_es_service, "es");
    g_es = R_SUCCEEDED(rc);
    if (!g_es) logLine("es: %x", rc);

    if (FILE* f = fopen(kList, "rb")) {
        Unfinished u;
        int n = 0;
        while (g_ncm && fread(&u, sizeof u, 1, f) == 1) {
            NcmContentStorage cs;
            if (R_FAILED(ncmOpenContentStorage(&cs, NcmStorageId(u.storage)))) continue;
            ncmContentStorageDeletePlaceHolder(&cs, &u.id);
            ncmContentStorageClose(&cs);
            n++;
        }
        fclose(f);
        if (g_ncm) remove(kList);
        logLine("install: %d unfinished parts of an earlier run removed", n);
    }
}

void titlesExit() {
    if (g_es) serviceClose(&g_es_service);
    if (g_ns) { serviceClose(&g_app); nsExit(); }
    if (g_ncm) ncmExit();
    g_es = g_ns = g_ncm = false;
}

Err openTarget(bool toSystemMemory, std::unique_ptr<Target>& out, std::string* why) {
    auto t = std::make_unique<SwitchTarget>();
    if (!g_ncm || !t->open(toSystemMemory ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard)) {
        if (why) *why = "The console doesn't allow installing right now (" + t->lastError() + ")";
        logLine("install: storage can't be opened, %s", t->lastError().c_str());
        return Err::Io;
    }
    out = std::move(t);
    return Err::Ok;
}

u32 gameCardNow() {
    FsGameCardHandle h;
    return cardHandle(&h) ? h.value + 1 : 0;
}

Err openShelf(std::unique_ptr<Shelf>& out, std::string* why) {
    if (!g_ncm) {
        if (why) *why = "The console doesn't show its titles right now";
        return Err::Io;
    }
    auto s = std::make_unique<SwitchShelf>();
    s->open();
    out = std::move(s);
    return Err::Ok;
}

}  // namespace nxd
