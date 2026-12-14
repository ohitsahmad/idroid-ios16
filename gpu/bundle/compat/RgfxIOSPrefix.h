// SPDX-License-Identifier: GPL-2.0-or-later OR LGPL-3.0-or-later

// The prefix of every ObjC++ file of reims-vgpu's guest bundle where it is built for iOS, in
// place of its src/RgfxSdkCompat.h (which declares macOS 27 names for older macOS SDKs).
//
// The bundle is written against the macOS SDK. The iOS SDK declares the same Metal and IOKit
// interfaces and marks the Mac-only members unavailable (managed storage, the 24-bit depth
// formats, the render-target barrier, didModifyRange:, IOConnectAddClient), which makes a use
// of one an error. The bundle's uses stay as they are: they are the paths a Mac application
// takes, and iOS's Metal never hands the device those values. So the two frameworks' headers
// are read here once with the unavailability marks lifted, and nowhere else.
#ifndef IDROID_RGFX_IOS_PREFIX_H_
#define IDROID_RGFX_IOS_PREFIX_H_

#include <Availability.h>
#include <os/availability.h>

#pragma push_macro("API_UNAVAILABLE")
#pragma push_macro("__API_UNAVAILABLE")
#undef API_UNAVAILABLE
#undef __API_UNAVAILABLE
#define API_UNAVAILABLE(...)
#define __API_UNAVAILABLE(...)
#import <Metal/Metal.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/IOReturn.h>
#pragma pop_macro("__API_UNAVAILABLE")
#pragma pop_macro("API_UNAVAILABLE")

// A Mac's GPU location, which the iOS SDK leaves out altogether (MTLDevice.h on macOS).
typedef NS_ENUM(NSUInteger, MTLDeviceLocation) {
	MTLDeviceLocationBuiltIn = 0,
	MTLDeviceLocationSlot = 1,
	MTLDeviceLocationExternal = 2,
	MTLDeviceLocationUnspecified = NSUIntegerMax,
};

// Four Metal names the bundle uses that this SDK does not declare: the sources are written
// against the iOS 27 SDK (their own RgfxSdkCompat.h says as much for macOS 27), and the runner's
// newest is 26.5. Every use is either behind respondsToSelector: or on a path that answers
// RGFX_UNSUPPORTED, so declaring them changes nothing a device sees; they are only what the
// compiler needs to read the file. Off when the SDK is 27 or newer, which declares them itself.
#if defined(__IPHONE_OS_VERSION_MAX_ALLOWED) && __IPHONE_OS_VERSION_MAX_ALLOWED < 270000
// A compute pipeline's forward-progress promise: Automatic (0) and Weak (1) are the two the
// sources name, the guest answering 1 where its descriptor says 0.
typedef NS_ENUM(NSInteger, MTLForwardProgressUsage) {
	MTLForwardProgressUsageAutomatic = 0,
	MTLForwardProgressUsageWeak = 1,
};
@interface MTLComputePipelineDescriptor (RgfxIOSCompat)
@property (readonly) MTLForwardProgressUsage forwardProgressUsage;
@end
// A texture view's lowest level, which the sources read only when the descriptor answers for it.
@interface MTLTextureViewDescriptor (RgfxIOSCompat)
@property (readonly) float minLOD;
@end
// A tensor's plane, and the attachments a tensor is made over: both only ever appear in a
// signature of a method that answers RGFX_UNSUPPORTED("tensors").
typedef NSInteger MTLTensorPlaneType;
@class MTLTensorBufferAttachments;
#endif

#endif
