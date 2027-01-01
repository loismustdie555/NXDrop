// SPDX-License-Identifier: GPL-2.0-only
#include "platform/switch/saves.hpp"
#include "core/log.hpp"
#include "platform/switch/net.hpp"
#include "platform/switch/sdfs.hpp"
#include "platform/switch/titles.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cstring>
#include <switch.h>

namespace nxd {

namespace {

// Everything a save is made of. It counts only after commit().
class SaveDir : public SaveFs {
public:
    SaveDir(FsFileSystem f) : own_(f), fs_(&own_) {}
    ~SaveDir() override { fsFsClose(&own_); }
    Err list(const std::string& d, std::vector<Entry>& o) override { return fs_.list(d, o); }
    Err stat(const std::string& p, Entry& o) override { return fs_.stat(p, o); }
    std::string date(const std::string& p) override { return fs_.date(p); }
    Err mkdir(const std::string& p) override { return fs_.mkdir(p); }
    Err removeFile(const std::string& p) override { return fs_.removeFile(p); }
    Err removeTree(const std::string& p) override { return fs_.removeTree(p); }
    Err rename(const std::string& a, const std::string& b, bool d) override { return fs_.rename(a, b, d); }
    Err space(u64* t, u64* f) override { return fs_.space(t, f); }
    Err create(const std::string& p, u64 n, bool) override { return fs_.create(p, n, false); }
    Err open(const std::string& p, bool w, std::unique_ptr<RawFile>& o) override { return fs_.open(p, w, o); }
    Err commit() override {
        const Result rc = fsFsCommit(&own_);
        if (R_SUCCEEDED(rc)) return Err::Ok;
        logLine("saves: commit 2%03u-%04u", unsigned(R_MODULE(rc)), unsigned(R_DESCRIPTION(rc)));
        return R_MODULE(rc) == 2 && R_DESCRIPTION(rc) >= 30 && R_DESCRIPTION(rc) <= 45 ? Err::Full : Err::Io;
    }
private:
    FsFileSystem own_;
    SdFs fs_;
};

class SwitchSaves : public SaveSystem {
public:
    SwitchSaves() {
        Result rc = accountInitialize(AccountServiceType_Administrator);
        if (R_FAILED(rc)) rc = accountInitialize(AccountServiceType_System);
        if (R_FAILED(rc)) rc = accountInitialize(AccountServiceType_Application);
        acc_ = R_SUCCEEDED(rc);
        if (!acc_) logLine("acc: %x", rc);
    }
    ~SwitchSaves() override { if (acc_) accountExit(); }

    std::vector<User> users() override {
        std::vector<User> r;
        AccountUid u[ACC_USER_LIST_SIZE];
        s32 n = 0;
        if (!acc_ || R_FAILED(accountListAllUsers(u, ACC_USER_LIST_SIZE, &n))) return r;
        for (s32 i = 0; i < n; i++) {
            AccountProfile p;
            AccountProfileBase b = {};
            User x{{u[i].uid[0], u[i].uid[1]}, ""};
            if (R_SUCCEEDED(accountGetProfile(&p, u[i]))) {
                if (R_SUCCEEDED(accountProfileGet(&p, nullptr, &b))) x.name.assign(b.nickname, strnlen(b.nickname, sizeof b.nickname));
                accountProfileClose(&p);
            }
            if (x.name.empty()) x.name = "User " + std::to_string(i + 1);
            r.push_back(std::move(x));
        }
        return r;
    }

    Err list(std::vector<SaveKey>& out) override {
        std::lock_guard g(m_);
        const Err e = refresh();
        for (const auto& [k, i] : there_) out.push_back(k);
        return e;
    }

    bool title(u64 app, std::string* name, std::vector<u8>* icon) override { return titleData(app, name, icon, nullptr); }

    Err sizes(const SaveKey& k, SaveSize* s) override {
        FsSaveDataInfo i;
        if (!info(k, &i)) return Err::NotFound;
        FsSaveDataExtraData x = {};
        if (const Err e = check(fsReadSaveDataFileSystemExtraDataBySaveDataSpaceId(&x, sizeof x, FsSaveDataSpaceId(i.save_data_space_id), i.save_data_id)); e != Err::Ok) return e == Err::NotFound ? Err::Io : e;
        *s = {u64(x.data_size), u64(x.journal_size), x.owner_id, x.timestamp};
        return Err::Ok;
    }

    bool wanted(const SaveKey& k, SaveSize* s) override {
        std::vector<u8> d;
        if (!titleData(k.app, nullptr, nullptr, &d)) return false;
        NacpStruct n;
        memcpy(&n, d.data(), sizeof n);
        const bool dev = k.type == kDeviceSave;
        s->data = u64(std::max<s64>(0, s64(dev ? n.device_save_data_size : n.user_account_save_data_size)));
        s->journal = u64(std::max<s64>(0, s64(dev ? n.device_save_data_journal_size : n.user_account_save_data_journal_size)));
        s->owner = n.save_data_owner_id;
        if (s->data > 1ull << 34 || s->journal > 1ull << 34) *s = {};
        return true;
    }

    Err open(const SaveKey& k, bool write, std::unique_ptr<SaveFs>& out) override {
        FsSaveDataInfo i;
        if (!info(k, &i)) return Err::NotFound;
        const FsSaveDataAttribute a = attribute(k);
        const FsSaveDataSpaceId space = FsSaveDataSpaceId(i.save_data_space_id);
        FsFileSystem f;
        Result rc = write ? fsOpenSaveDataFileSystem(&f, space, &a) : fsOpenReadOnlySaveDataFileSystem(&f, space, &a);
        if (!write && R_FAILED(rc) && !(R_MODULE(rc) == 2 && R_DESCRIPTION(rc) == 7)) rc = fsOpenSaveDataFileSystem(&f, space, &a);
        if (const Err e = check(rc); e != Err::Ok) return e;
        out = std::make_unique<SaveDir>(f);
        return Err::Ok;
    }

    Err create(const SaveKey& k, const SaveSize& s) override {
        const FsSaveDataAttribute a = attribute(k);
        FsSaveDataCreationInfo c = {};
        c.save_data_size = s64(s.data);
        c.journal_size = s64(s.journal);
        c.available_size = 0x4000;
        c.owner_id = s.owner;
        c.save_data_space_id = FsSaveDataSpaceId_User;
        FsSaveDataMetaInfo m = {};
        if (k.type == kAccountSave) { m.size = 0x40060; m.type = FsSaveDataMetaType_Thumbnail; }      // the picture that some games keep
        const Err e = check(fsCreateSaveDataFileSystem(&a, &c, &m));
        std::lock_guard g(m_);
        refresh();
        return e;
    }

    Err extend(const SaveKey& k, u64 data, u64 journal) override {
        FsSaveDataInfo i;
        if (!info(k, &i)) return Err::NotFound;
        return check(fsExtendSaveDataFileSystem(FsSaveDataSpaceId(i.save_data_space_id), i.save_data_id, s64(data), s64(journal)));
    }

    Err remove(const SaveKey& k) override {
        FsSaveDataInfo i;
        if (!info(k, &i)) return Err::NotFound;
        const Err e = check(fsDeleteSaveDataFileSystemBySaveDataSpaceId(FsSaveDataSpaceId(i.save_data_space_id), i.save_data_id));
        std::lock_guard g(m_);
        refresh();
        return e;
    }

    std::string lastError() override {
        char b[16];
        snprintf(b, sizeof b, "2%03u-%04u", unsigned(R_MODULE(rc_)), unsigned(R_DESCRIPTION(rc_)));
        return b;
    }

private:
    static FsSaveDataAttribute attribute(const SaveKey& k) {
        FsSaveDataAttribute a = {};
        a.application_id = k.app;
        a.uid.uid[0] = k.user.a;
        a.uid.uid[1] = k.user.b;
        a.save_data_type = k.type;
        a.save_data_rank = FsSaveDataRank_Primary;
        a.save_data_index = k.index;
        return a;
    }
    Err check(Result rc) {
        if (R_SUCCEEDED(rc)) return Err::Ok;
        rc_ = rc;
        logLine("saves: 2%03u-%04u", unsigned(R_MODULE(rc)), unsigned(R_DESCRIPTION(rc)));
        if (R_MODULE(rc) != 2) return Err::Io;
        const u32 d = R_DESCRIPTION(rc);
        return d == 1 || d == 1002 ? Err::NotFound : d == 7 ? Err::Busy : d >= 30 && d <= 45 ? Err::Full : Err::Io;
    }
    bool info(const SaveKey& k, FsSaveDataInfo* i) {
        std::lock_guard g(m_);
        auto it = there_.find(k);
        if (it == there_.end()) { refresh(); it = there_.find(k); }
        if (it == there_.end()) return false;
        *i = it->second;
        return true;
    }
    Err refresh() {
        there_.clear();
        Err e = Err::Ok;
        for (const FsSaveDataSpaceId s : {FsSaveDataSpaceId_User, FsSaveDataSpaceId_SdUser}) {
            FsSaveDataInfoReader r;
            if (const Result rc = fsOpenSaveDataInfoReader(&r, s); R_FAILED(rc)) { if (s == FsSaveDataSpaceId_User) e = check(rc); continue; }
            std::vector<FsSaveDataInfo> b(64);
            for (s64 n = 1; n > 0;) {
                n = 0;
                if (R_FAILED(rc_ = fsSaveDataInfoReaderRead(&r, b.data(), b.size(), &n))) { e = Err::Io; break; }
                for (s64 i = 0; i < n; i++) {
                    const FsSaveDataInfo& x = b[size_t(i)];
                    if ((x.save_data_type != FsSaveDataType_Account && x.save_data_type != FsSaveDataType_Device) || x.save_data_rank != FsSaveDataRank_Primary) continue;
                    if (x.application_id < 0x0100000000010000ull) continue;                     // the system's own programs
                    there_.insert({{x.application_id, {x.uid.uid[0], x.uid.uid[1]}, x.save_data_type, x.save_data_index}, x});
                }
            }
            fsSaveDataInfoReaderClose(&r);
        }
        return e;
    }
    bool acc_ = false;
    std::mutex m_;
    std::map<SaveKey, FsSaveDataInfo> there_;
    Result rc_ = 0;
};

// ---- from console to console without a router, as games do it for "local play" ----

constexpr u16 kScene = 0x4E58;                                      // "NX": to tell our networks from those of games
const u8 kWord[16] = {'N', 'X', 'D', 'r', 'o', 'p', ' ', 's', 'a', 'v', 'e', 's', ' ', '1', '.', '0'};

// Local wireless keeps games apart: the service asks the system which game the caller belongs to, and only consoles with
// the same answer may meet. NXDrop runs inside whatever game was held with R, so two consoles with different games would
// never find a way to each other. A caller that is no game gets the number 0, and two zeros may meet: that is how
// programs opened through the Album, and background modules, do it. So while the service is being opened, NXDrop names a
// system module instead of the game. Atmosphere's kernel lets that through (kern_k_server_session.cpp, made for its own
// mitm modules); any other kernel puts the real number back, and then the old rule holds, which anyGame() finds out.
thread_local u64 g_callAs = 0;
u64 noGame() {
#ifdef NXD_EMULATOR
    return 0x51;                                            // an emulator has no pm:dmnt, and doesn't look at the number
#endif
    static const u64 pid = [] {
        u64 p = 0;
        if (R_FAILED(pmdmntInitialize())) return u64(0);
        if (R_FAILED(pmdmntGetProcessId(&p, 0x0100000000000021))) p = 0;          // psc: always there, has nothing to do with wireless
        pmdmntExit();
        return p;
    }();
    return pid;
}
bool insideGame() { const AppletType t = appletGetAppletType(); return t == AppletType_Application || t == AppletType_SystemApplication; }

class LdnNearby : public Nearby {
public:
    ~LdnNearby() override { shut(); }
    bool begin(std::string* why) {
        for (int i = 0; i < 3; i++) {
            if (next()) return true;
            way_ = 0;
            svcSleepThread(300'000'000);
        }
        fault(rc_, "start", why);
        return false;
    }
    Err host(const Beacon& b, std::string* why) override {
        const LdnSecurityConfig sec = security();
        const LdnUserConfig me = user();
        const std::vector<u8> say = b.pack();
        Result rc = 0;
        do {
            LdnNetworkConfig net = {};
            net.intent_id.local_communication_id = -1;              // the service fills in the caller's own
            net.intent_id.scene_id = kScene;
            net.node_count_max = 4;
            net.local_communication_version = 1;
            rc = ldnOpenAccessPoint();
            if (R_SUCCEEDED(rc)) rc = ldnCreateNetwork(&sec, &me, &net);
            if (R_SUCCEEDED(rc)) rc = ldnSetAdvertiseData(say.data(), std::min<size_t>(say.size(), 0x180));
            LdnNetworkInfo now = {};
            if (R_SUCCEEDED(rc)) rc = ldnGetNetworkInfo(&now);
            any_ = R_SUCCEEDED(rc) && !now.network_id.intent_id.local_communication_id;
            logLine("ldn: host %x, network %llx", rc, (unsigned long long)now.network_id.intent_id.local_communication_id);
        } while (R_FAILED(rc) && next());
        return R_SUCCEEDED(rc) ? Err::Ok : fault(rc, "host", why);
    }
    Err look(std::vector<Peer>& found, std::string* why) override {
        Result rc = station();
        while (R_FAILED(rc) && next()) rc = station();
        if (R_FAILED(rc)) return fault(rc, "look", why);
        scan();
        found.clear();
        for (const LdnNetworkInfo& n : nets_) {
            Peer p;
            if (!p.beacon.parse(n.advertise_data, std::min<size_t>(n.advertise_data_size, sizeof n.advertise_data))) continue;
            p.key = name(n);
            p.anyGame = !n.network_id.intent_id.local_communication_id;
            found.push_back(std::move(p));
        }
        return Err::Ok;
    }
    Err join(const Peer& p, u32* address, std::string* why) override {
        const LdnSecurityConfig sec = security();
        const LdnUserConfig me = user();
        Result rc = 0;
        for (int i = 0; i < 12; i++) {                              // the first try often fails even if all is well
            if (i && i % 3 == 0 && !next()) { way_ = 0; if (!next()) break; }       // three times refused: another way in
            for (int k = 0; k < 3 && R_SUCCEEDED(station()); k++) {
                scan();
                if (std::any_of(nets_.begin(), nets_.end(), [&](const auto& n) { return name(n) == p.key; })) break;
                svcSleepThread(200'000'000);
            }
            for (const LdnNetworkInfo& n : nets_) {
                if (name(n) != p.key) continue;
                if (R_FAILED(rc = ldnConnect(&sec, &me, 1, 0, &n))) { logLine("ldn: connect %x", rc); break; }
                LdnNetworkInfo now = {};
                for (int k = 0; k < 20; k++) {
                    if (R_SUCCEEDED(rc = ldnGetNetworkInfo(&now)) && now.nodes[0].ip_addr.addr) { *address = htonl(now.nodes[0].ip_addr.addr); return Err::Ok; }
                    svcSleepThread(100'000'000);
                }
                break;
            }
            svcSleepThread(300'000'000);
        }
        fault(rc, "join", why);
        other_ = p.beacon.opened != openedWith();
        if (!other_) *why = "The other console can't be reached. Hold both consoles close together and try again";
        return Err::Io;
    }
    bool anyGame() override { return any_; }
    bool otherGame() override { return other_; }
private:
    void shut() {
        if (!on_) return;
        LdnState s = LdnState_None;
        ldnGetState(&s);
        if (s == LdnState_AccessPointCreated) ldnDestroyNetwork();
        if (s == LdnState_AccessPointCreated || s == LdnState_AccessPoint) ldnCloseAccessPoint();
        if (s == LdnState_StationConnected) ldnDisconnect();
        if (s == LdnState_StationConnected || s == LdnState_Station) ldnCloseStation();
        ldnExit();
        on_ = false;
    }
    // Opens the service in the next way that works: as no game before as the game, and the system's own service before the
    // other one, which adds a check that not every pair of consoles passes [ldn-link].
    bool next() {
        shut();
        const bool game = insideGame();
        while (way_ < 4) {
            const int w = way_++;
            const u64 as = w < 2 && game ? noGame() : 0;
            const LdnServiceType s = w % 2 ? LdnServiceType_User : LdnServiceType_System;
            if (w < 2 ? game && !as : !game) continue;              // not possible here, or the same as before
#ifdef NXD_EMULATOR
            if (s == LdnServiceType_System) continue;
#endif
            g_callAs = as;
            rc_ = ldnInitialize(s);
            g_callAs = 0;
            logLine("ldn: open %x, %s, %s", rc_, s == LdnServiceType_System ? "system" : "user", as ? "as no game" : game ? "as the game" : "from the Album");
            if (R_SUCCEEDED(rc_)) return on_ = true;
        }
        return false;
    }
    static LdnSecurityConfig security() {
        LdnSecurityConfig s = {};
        s.security_mode = LdnSecurityMode_Product;
        s.passphrase_size = sizeof kWord;
        memcpy(s.passphrase, kWord, sizeof kWord);
        return s;
    }
    static LdnUserConfig user() { LdnUserConfig u = {}; strcpy(u.user_name, "NXDrop"); return u; }        // plain letters only: others are refused
    static std::string name(const LdnNetworkInfo& n) { char b[16]; const u8* a = n.common.bssid.addr; snprintf(b, sizeof b, "%02x%02x%02x%02x%02x%02x", a[0], a[1], a[2], a[3], a[4], a[5]); return b; }
    Result station() {
        LdnState s = LdnState_None;
        ldnGetState(&s);
        if (s == LdnState_Station) return 0;
        if (s == LdnState_StationConnected) return ldnDisconnect();
        return ldnOpenStation();
    }
    void scan() {
        LdnScanFilter f = {};
        f.network_id.intent_id.scene_id = kScene;
        f.flags = LdnScanFilterFlag_SceneId;
        nets_.assign(0x18, {});
        s32 n = 0;
        if (const Result rc = ldnScan(0, &f, nets_.data(), s32(nets_.size()), &n); R_FAILED(rc)) { logLine("ldn: scan %x", rc); n = 0; }
        nets_.resize(size_t(std::clamp<s32>(n, 0, 0x18)));
    }
    static Err fault(Result rc, const char* what, std::string* why) {
        char b[160];
        logLine("ldn: %s %x", what, rc);
        snprintf(b, sizeof b, "Local wireless can't be used right now (2%03u-%04u). Is flight mode on? \"Same Wi-Fi\" may work", unsigned(R_MODULE(rc)), unsigned(R_DESCRIPTION(rc)));
        *why = b;
        return Err::Io;
    }
    bool on_ = false, any_ = false, other_ = false;
    int way_ = 0;
    Result rc_ = 0;
    std::vector<LdnNetworkInfo> nets_;
};

class RouterNearby : public WifiNearby {
public:
    explicit RouterNearby(std::vector<u32> to) : WifiNearby(std::move(to)) {}
    ~RouterNearby() override { nifmExit(); }
};

}  // namespace

// Every message of this program to a service passes here (Makefile: --wrap). Only one that carries a process number is touched.
extern "C" Result __real_svcSendSyncRequest(Handle h);
extern "C" Result __wrap_svcSendSyncRequest(Handle h) {
    if (g_callAs) {
        u32* m = static_cast<u32*>(armGetTls());
        if ((m[1] >> 31) && (m[2] & 1)) { const u64 v = 0xFFFE000000000000ull | g_callAs; memcpy(m + 3, &v, sizeof v); }
    }
    return __real_svcSendSyncRequest(h);
}

std::unique_ptr<SaveSystem> openSaves() { return std::make_unique<SwitchSaves>(); }

std::unique_ptr<Nearby> openNearby(bool direct, std::string* why) {
    if (!network(why)) return nullptr;
    if (direct) {
        auto n = std::make_unique<LdnNearby>();
        if (!n->begin(why)) return nullptr;
        return n;
    }
    u32 ip = 0, mask = 0, gate = 0, d1 = 0, d2 = 0;
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) { *why = "The network can't be used"; return nullptr; }
    if (R_FAILED(nifmGetCurrentIpConfigInfo(&ip, &mask, &gate, &d1, &d2)) || !ip) { nifmExit(); *why = "This console is not connected to Wi-Fi. Connect it in System Settings, or use \"Local Wireless\""; return nullptr; }
    return std::make_unique<RouterNearby>(std::vector<u32>{ip | ~mask});
}

std::string consoleName() {
    SetSysDeviceNickName n = {};
    if (R_SUCCEEDED(setsysInitialize())) { setsysGetDeviceNickname(&n); setsysExit(); }
    const std::string s(n.nickname, strnlen(n.nickname, sizeof n.nickname));
    return s.empty() ? "Nintendo Switch" : s;
}

std::string openedWith() {
    static const std::string s = [] {
        const AppletType t = appletGetAppletType();
        if (t != AppletType_Application && t != AppletType_SystemApplication) return std::string("the Album");
        u64 id = 0;
        std::string n;
        svcGetInfo(&id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
        titleData(id, &n, nullptr, nullptr);
        return n.empty() ? "game " + hex16(id) : n;
    }();
    return s;
}

#ifdef NXD_EMULATOR
// The whole way through the file system service itself, with invented games. Needs an emulator with a real implementation of saves.
void testSaves() {
    int bad = 0, all = 0;
    auto want = [&](bool ok, const char* what) { all++; if (!ok) bad++; logLine("selftest: saves: %s %s", what, ok ? "good" : "WRONG"); };
    SdFs card;
    SwitchSaves sys;
    const auto users = sys.users();
    want(!users.empty(), "users");
    if (users.empty()) return;
    logLine("selftest: user %s", users[0].name.c_str());
    using Files = std::map<std::string, std::vector<u8>>;
    auto noise = [](size_t n, u32 r) { std::vector<u8> v(n); for (u8& b : v) { r = r * 1664525 + 1013904223; b = u8(r >> 24); } return v; };
    auto read = [&](const SaveKey& k) {
        Files f;
        std::unique_ptr<SaveFs> fs;
        Tree t;
        if (sys.open(k, false, fs) != Err::Ok || readTree(*fs, t) != Err::Ok) return f;
        for (auto& [p, n] : t.files) { std::vector<u8> v(n); size_t got = 0; std::unique_ptr<RawFile> x; if (fs->open(p, false, x) == Err::Ok && n) x->read(0, v.data(), n, &got); f[p] = std::move(v); }
        for (auto& d : t.folders) f[d + "/"] = {};
        return f;
    };
    auto write = [&](const SaveKey& k, const Files& f) {
        std::unique_ptr<SaveFs> fs;
        if (sys.open(k, true, fs) != Err::Ok) return false;
        std::vector<Entry> old;
        fs->list("/", old);
        for (auto& e : old) { if (e.dir) fs->removeTree("/" + e.name); else fs->removeFile("/" + e.name); }
        if (fs->commit() != Err::Ok) return false;
        for (auto& [p, v] : f) {
            if (p.back() == '/') { if (fs->mkdir(p.substr(0, p.size() - 1)) != Err::Ok) return false; continue; }
            std::unique_ptr<RawFile> x;
            if (fs->create(p, v.size(), false) != Err::Ok || fs->open(p, true, x) != Err::Ok || (!v.empty() && x->write(0, v.data(), v.size()) != Err::Ok)) return false;
            x.reset();
            if (fs->commit() != Err::Ok) return false;
        }
        return true;
    };
    const SaveKey a{0x0100ABCD00010000, users[0].id, kAccountSave, 0}, b{0x0100ABCD00020000, {}, kDeviceSave, 0};
    if (FILE* f = fopen("sdmc:/selftest/look.txt", "r")) {                // what the PC helper has put in
        fclose(f);
        for (const SaveKey& k : {a, b}) for (auto& [p, v] : read(k)) logLine("look: %llX %s %zu %08x", (unsigned long long)k.app, p.c_str(), v.size(), unsigned(nxd::crc32(0, v.data(), v.size())));
        return;
    }
    for (const SaveKey& k : {a, b}) sys.remove(k);
    Files one{{"/a.sav", noise(300000, 1)}, {"/dir/", {}}, {"/dir/b.sav", noise(70000, 2)}, {"/empty.sav", {}}}, two{{"/a.sav", noise(1000, 3)}, {"/other/", {}}, {"/other/c", noise(20, 4)}};
    SaveSize s{0x200000, 0x100000, a.app, 0};
    want(sys.create(a, s) == Err::Ok, "create one for a user");
    want(sys.create(b, s) == Err::Ok, "create one for all users");
    want(write(a, one) && read(a) == one, "write");
    want(write(b, two) && read(b) == two, "write the other");
    std::vector<SaveKey> list;
    want(sys.list(list) == Err::Ok && std::count(list.begin(), list.end(), a) == 1 && std::count(list.begin(), list.end(), b) == 1, "list");
    SaveSize now;
    want(sys.sizes(a, &now) == Err::Ok && now.data >= s.data && now.journal >= s.journal && now.owner == a.app, "sizes");
    logLine("selftest: %llu + %llu, time %llu", (unsigned long long)now.data, (unsigned long long)now.journal, (unsigned long long)now.time);
    Saves x(card, sys);
    x.reload();
    auto idle = [&] { while (x.loading() || x.view().running) svcSleepThread(5'000'000); };
    auto done = [&] { idle(); const auto v = x.view(); x.forget(); for (auto& r : v.results) logLine("selftest:   %s: %s", r.name.c_str(), r.note.c_str()); return !v.results.empty() && std::all_of(v.results.begin(), v.results.end(), [](auto& r) { return r.ok; }); };
    idle();
    x.startBackup({a, b});
    want(done() && !x.backups(a).empty() && !x.backups(b).empty(), "back up");
    const std::string zip = x.backups(a).empty() ? "" : x.backups(a)[0].path;
    want(write(a, two) && x.startRestore({{zip, a}}) && done() && read(a) == one, "restore");
    // a save that is much too small has to grow
    want(sys.remove(a) == Err::Ok && read(a).empty(), "remove");
    want(sys.create(a, {0x40000, 0x40000, a.app, 0}) == Err::Ok && x.startRestore({{zip, a}}) && done() && read(a) == one, "restore into a small one");
    // none there
    sys.remove(a);
    want(x.startRestore({{zip, a}}) && done() && read(a) == one, "restore where there is none");
    for (const SaveKey& k : {a, b}) sys.remove(k);
    for (const auto& k : x.backups()) if (k.note.key.app >> 16 == 0x0100ABCD0001 || k.note.key.app >> 16 == 0x0100ABCD0002) x.removeBackup(k.path);
    idle();
    logLine("selftest: saves: %d of %d good", all - bad, all);

    // Two emulators, two consoles: link.txt says who sends and in which way.
    char who[16] = {}, how[16] = {};
    if (FILE* f = fopen("sdmc:/selftest/link.txt", "r")) { const int n = fscanf(f, "%15s %15s", who, how); fclose(f); if (n != 2) return; } else return;
    const bool sends = !strcmp(who, "send"), direct = !strcmp(how, "direct");
    if (sends) {
        want(sys.create(a, s) == Err::Ok && sys.create(b, s) == Err::Ok && write(a, one) && write(b, two), "make some to send");
        x.reload();
        idle();
    }
    SaveLink link(x, openNearby);
    const Beacon me{sends ? "Console A" : "Console B", openedWith(), 0, u16(sends ? 2 : 0), sends ? 11u : 22u};
    int step = -1;
    if (sends) link.send({a, b}, me, direct); else link.receive(me, direct);
    for (int i = 0; i < 1200; i++, svcSleepThread(50'000'000)) {
        const auto v = link.view();
        if (v.step == SaveLink::Looking && !v.peers.empty() && step == SaveLink::Looking) { logLine("selftest: found %s", v.peers[0].beacon.name.c_str()); link.pick(v.peers[0].key); }
        if (int(v.step) == step) continue;
        step = v.step;
        logLine("selftest: link step %d, other %s, code %04d, %d offers", step, v.other.c_str(), v.code, int(v.offers.size()));
        if (step == SaveLink::AskSend) link.answer(true);
        if (step == SaveLink::Choosing) { std::vector<Uid> to; for (auto& o : v.offers) to.push_back(o.key.type == kAccountSave ? users[0].id : Uid{}); link.choose(std::vector<bool>(v.offers.size(), true), to); }
        if (step == SaveLink::Ended) { for (auto& r : v.results) logLine("selftest:   %s: %s", r.name.c_str(), r.note.c_str()); if (!v.why.empty()) logLine("selftest:   %s", v.why.c_str()); want(!v.failed && v.results.size() == 2, "link"); break; }
    }
    want(step == SaveLink::Ended, "link reached its end");
    link.stop();
    if (!sends) want(read(a) == one && read(b) == two, "what arrived is what was sent");
    logLine("selftest: %s %s: %d of %d good", who, how, all - bad, all);
}
#endif

}  // namespace nxd
