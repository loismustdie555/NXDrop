// NXDrop: numbers and data formats of the MTP protocol ("a phone in File Explorer").
// Names follow the USB "Media Transfer Protocol 1.1" document.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/text.hpp"
#include "core/types.hpp"
#include <cstring>

namespace nxd::ptp {

enum Op : u16 {
    GetDeviceInfo = 0x1001, OpenSession, CloseSession, GetStorageIDs, GetStorageInfo, GetNumObjects,
    GetObjectHandles, GetObjectInfo, GetObject, GetThumb, DeleteObject, SendObjectInfo, SendObject,
    GetDevicePropDesc = 0x1014, GetDevicePropValue = 0x1015, MoveObject = 0x1019, GetPartialObject = 0x101B,
    GetObjectPropsSupported = 0x9801, GetObjectPropDesc, GetObjectPropValue, SetObjectPropValue, GetObjectPropList,
    SendObjectPropList = 0x9808,
};

enum Rc : u16 {
    OK = 0x2001, GeneralError, SessionNotOpen, InvalidTransactionID, OperationNotSupported, ParameterNotSupported,
    IncompleteTransfer, InvalidStorageID, InvalidObjectHandle, DevicePropNotSupported, InvalidObjectFormatCode,
    StoreFull, ObjectWriteProtected, StoreReadOnly, AccessDenied, NoValidObjectInfo = 0x2015, DeviceBusy = 0x2019,
    InvalidParentObject = 0x201A, InvalidParameter = 0x201D, SessionAlreadyOpen = 0x201E, TransactionCancelled = 0x201F,
    InvalidDataset = 0x2023, InvalidObjectPropValue = 0xA803, GroupUnsupported = 0xA807, DepthUnsupported = 0xA808,
    ObjectTooLarge = 0xA809, ObjectPropNotSupported = 0xA80A,
};

enum Ev : u16 { ObjectAdded = 0x4002, ObjectRemoved = 0x4003, ObjectInfoChanged = 0x4007, StorageInfoChanged = 0x400C };

enum Prop : u16 {
    StorageID = 0xDC01, ObjectFormat = 0xDC02, ProtectionStatus = 0xDC03, ObjectSize = 0xDC04, ObjectFileName = 0xDC07,
    DateModified = 0xDC09, ParentObject = 0xDC0B, PersistentUID = 0xDC41,
};

constexpr u16 kFile = 0x3000, kFolder = 0x3001;                  // object formats
constexpr u16 kFriendlyName = 0xD402;                            // device property
constexpr u16 tU8 = 2, tU16 = 4, tU32 = 6, tU64 = 8, tU128 = 10, tStr = 0xFFFF;
constexpr u16 kCommand = 1, kData = 2, kResponse = 3, kEvent = 4;
constexpr u32 kRoot = 0xFFFFFFFF, kAll = 0xFFFFFFFF;
constexpr size_t kHeader = 12;

// Builds a data set, little endian.
struct Out {
    std::vector<u8> b;
    template <class T> void put(T v) { const size_t at = b.size(); b.resize(at + sizeof v); memcpy(b.data() + at, &v, sizeof v); }
    void u8_(u8 v) { put(v); }
    void u16_(u16 v) { put(v); }
    void u32_(u32 v) { put(v); }
    void u64_(u64 v) { put(v); }
    void u128_(u64 v) { put(v); put(u64(0)); }
    void str(std::string_view s) {
        std::vector<u16> w = utf8to16(s);
        if (w.size() > 254) {
            w.resize(254);
            if (w.back() >= 0xD800 && w.back() < 0xDC00) w.pop_back();
        }
        if (w.empty()) { u8_(0); return; }
        u8_(u8(w.size() + 1));
        for (u16 c : w) u16_(c);
        u16_(0);
    }
    void codes(std::initializer_list<u16> v) { u32_(u32(v.size())); for (u16 c : v) u16_(c); }
};

// Reads a data set. Running past the end sets bad and gives zeros, so a broken data set can't do harm.
struct In {
    const u8* p;
    size_t n, at = 0;
    bool bad = false;
    template <class T> T get() {
        T v{};
        if (at + sizeof v > n) { bad = true; at = n; return v; }
        memcpy(&v, p + at, sizeof v);
        at += sizeof v;
        return v;
    }
    void skip(size_t k) { if (k > n - at) { bad = true; at = n; } else at += k; }
    std::string str() {
        const u8 c = get<u8>();
        std::vector<u16> w(c);
        for (u16& x : w) x = get<u16>();
        while (!w.empty() && w.back() == 0) w.pop_back();
        return utf16to8(w.data(), w.size());
    }
};

}  // namespace nxd::ptp
