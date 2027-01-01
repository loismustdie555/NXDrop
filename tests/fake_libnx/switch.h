// An imitation of the few parts of libnx that source/platform/switch/usb.cpp uses, so that the real file can be
// tested on a PC. Behaviour as in libnx 4.12: events stay signalled until cleared, transfers are "posted" and
// finish later, a report lists the finished ones.
#pragma once
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32; typedef int64_t s64; typedef u32 Result;
#define R_FAILED(r) ((r) != 0)
#define R_SUCCEEDED(r) ((r) == 0)
struct Event { bool on = false; };
struct UEvent { bool on = false, autoclear = false; };
struct Waiter { Event* e = nullptr; UEvent* u = nullptr; };
struct UsbDsInterface { bool initialized; u8 interface_index; Event SetupEvent, CtrlInCompletionEvent, CtrlOutCompletionEvent; };
struct UsbDsEndpoint { bool initialized; Event CompletionEvent; };
struct UsbDsReportEntry { u32 id, requestedSize, transferredSize, urb_status; };
struct UsbDsReportData { UsbDsReportEntry report[8]; u32 report_count; };
enum UsbState { UsbState_Detached, UsbState_Attached, UsbState_Powered, UsbState_Default, UsbState_Address, UsbState_Configured, UsbState_Suspended };
enum UsbDeviceSpeed { UsbDeviceSpeed_None, UsbDeviceSpeed_Low, UsbDeviceSpeed_Full, UsbDeviceSpeed_High, UsbDeviceSpeed_Super };
#pragma pack(push, 1)
struct usb_device_descriptor { u8 bLength, bDescriptorType; u16 bcdUSB; u8 bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0; u16 idVendor, idProduct, bcdDevice; u8 iManufacturer, iProduct, iSerialNumber, bNumConfigurations; };
struct usb_interface_descriptor { u8 bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting, bNumEndpoints, bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface; };
struct usb_endpoint_descriptor { u8 bLength, bDescriptorType, bEndpointAddress, bmAttributes; u16 wMaxPacketSize; u8 bInterval; };
struct usb_ss_endpoint_companion_descriptor { u8 bLength, bDescriptorType, bMaxBurst, bmAttributes; u16 wBytesPerInterval; };
#pragma pack(pop)
enum { USB_DT_DEVICE = 1, USB_DT_INTERFACE = 4, USB_DT_ENDPOINT = 5, USB_DT_BOS = 15, USB_DT_DEVICE_CAPABILITY = 16, USB_DT_SS_ENDPOINT_COMPANION = 0x30, USB_DT_DEVICE_SIZE = 18, USB_DT_INTERFACE_SIZE = 9, USB_DT_ENDPOINT_SIZE = 7, USB_DT_SS_ENDPOINT_COMPANION_SIZE = 6, USB_ENDPOINT_IN = 0x80, USB_ENDPOINT_OUT = 0, USB_TRANSFER_TYPE_BULK = 2, USB_TRANSFER_TYPE_INTERRUPT = 3 };
void ueventCreate(UEvent*, bool); void ueventSignal(UEvent*); void ueventClear(UEvent*); Waiter waiterForUEvent(UEvent*); Waiter waiterForEvent(Event*);
Result waitSingle(Waiter, u64); Result waitObjects(s32*, const Waiter*, s32, u64); Result eventClear(Event*); Result eventWait(Event*, u64);
inline bool hosversionAtLeast(int, int, int) { return true; }
Result usbDsInitialize(); void usbDsExit(); Event* usbDsGetStateChangeEvent(); Result usbDsGetState(UsbState*); Result usbDsGetSpeed(UsbDeviceSpeed*);
Result usbDsAddUsbLanguageStringDescriptor(u8*, const u16*, u16); Result usbDsAddUsbStringDescriptor(u8*, const char*);
Result usbDsSetUsbDeviceDescriptor(UsbDeviceSpeed, usb_device_descriptor*); Result usbDsSetBinaryObjectStore(const void*, size_t);
Result usbDsRegisterInterface(UsbDsInterface**); Result usbDsInterface_AppendConfigurationData(UsbDsInterface*, UsbDeviceSpeed, const void*, size_t);
Result usbDsInterface_RegisterEndpoint(UsbDsInterface*, UsbDsEndpoint**, u8); Result usbDsInterface_EnableInterface(UsbDsInterface*); Result usbDsEnable();
Result usbDsEndpoint_Cancel(UsbDsEndpoint*); Result usbDsEndpoint_PostBufferAsync(UsbDsEndpoint*, void*, size_t, u32*); Result usbDsEndpoint_GetReportData(UsbDsEndpoint*, UsbDsReportData*);
Result usbDsParseReportData(UsbDsReportData*, u32, u32*, u32*);
Result usbDsInterface_GetSetupPacket(UsbDsInterface*, void*, size_t); Result usbDsInterface_StallCtrl(UsbDsInterface*);
Result usbDsInterface_CtrlInPostBufferAsync(UsbDsInterface*, void*, size_t, u32*); Result usbDsInterface_CtrlOutPostBufferAsync(UsbDsInterface*, void*, size_t, u32*);
Result usbDsInterface_GetCtrlInReportData(UsbDsInterface*, UsbDsReportData*); Result usbDsInterface_GetCtrlOutReportData(UsbDsInterface*, UsbDsReportData*);
