// SPDX-License-Identifier: GPL-3.0-or-later

// Reads an IOSurface back through the firmware's own framework, then dumps the client
// object the framework hands back. The values are distinctive on purpose: finding them in
// the dump says which offsets of ikernel's create/lookup reply iOS 16 actually reads, and
// the getters say whether the framework agrees with what the surface was made with.
#include <CoreFoundation/CoreFoundation.h>
#include <stdint.h>
#include <stdio.h>

typedef struct __IOSurface* IOSurfaceRef;
extern IOSurfaceRef IOSurfaceCreate(CFDictionaryRef properties);
extern size_t IOSurfaceGetWidth(IOSurfaceRef);
extern size_t IOSurfaceGetHeight(IOSurfaceRef);
extern size_t IOSurfaceGetBytesPerRow(IOSurfaceRef);
extern size_t IOSurfaceGetAllocSize(IOSurfaceRef);
extern uint32_t IOSurfaceGetPixelFormat(IOSurfaceRef);
extern uint32_t IOSurfaceGetID(IOSurfaceRef);
extern size_t IOSurfaceGetBytesPerElement(IOSurfaceRef);
extern size_t IOSurfaceGetPlaneCount(IOSurfaceRef);
extern void* IOSurfaceGetBaseAddress(IOSurfaceRef);

static CFStringRef S(const char* s) {
  return CFStringCreateWithCString(kCFAllocatorDefault, s, kCFStringEncodingUTF8);
}

int main(void) {
  const int32_t width = 0x1111, height = 0x2222, bpe = 4, fmt = 0x42475241;  // 'BGRA'
  CFStringRef kWidth = S("IOSurfaceWidth"), kHeight = S("IOSurfaceHeight");
  CFStringRef kBytes = S("IOSurfaceBytesPerElement"), kFormat = S("IOSurfacePixelFormat");
  CFNumberRef vWidth = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &width);
  CFNumberRef vHeight = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &height);
  CFNumberRef vBytes = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &bpe);
  CFNumberRef vFormat = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fmt);
  const void* keys[4] = {kWidth, kHeight, kBytes, kFormat};
  const void* vals[4] = {vWidth, vHeight, vBytes, vFormat};
  CFDictionaryRef props = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 4,
                                             &kCFTypeDictionaryKeyCallBacks,
                                             &kCFTypeDictionaryValueCallBacks);
  IOSurfaceRef s = IOSurfaceCreate(props);
  printf("iosurf: client %p\n", (void*)s);
  if (!s) {
    printf("iosurf: create failed\n");
    return 1;
  }
  printf("iosurf: width %zu height %zu bpr %zu alloc %zu fmt 0x%08x id %u\n",
         IOSurfaceGetWidth(s), IOSurfaceGetHeight(s), IOSurfaceGetBytesPerRow(s),
         IOSurfaceGetAllocSize(s), IOSurfaceGetPixelFormat(s), IOSurfaceGetID(s));
  printf("iosurf: bpe %zu planes %zu base %p\n", IOSurfaceGetBytesPerElement(s),
         IOSurfaceGetPlaneCount(s), IOSurfaceGetBaseAddress(s));
  const unsigned char* p = (const unsigned char*)s;
  for (int row = 0; row < 16; ++row) {
    printf("iosurf: %04x", row * 16);
    for (int i = 0; i < 16; ++i) printf(" %02x", p[row * 16 + i]);
    printf("\n");
  }
  return 0;
}
