#ifndef patch_h
#define patch_h

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Permanent patches (0 ok, -1 fail, no write); armeabi-v7a odd addr = Thumb.

// Target always returns value (bool normalized 0/1).
int patchBool(void *address, bool value);
int patchInt(void *address, int value);
int patchLong(void *address, long value);
int patchFloat(void *address, float value);
int patchDouble(void *address, double value);
int patchPtr(void *address, void *value);

// Target returns immediately.
int patchVoid(void *address);

// Load base by basename/full path, NULL if not found.
void *moduleBase(const char *module);

// PT_LOAD span incl. bss/gaps; 0 if not found.
size_t moduleSize(const char *module);

// Maps-validated own-process access; -1 on unmapped/PROT_NONE/gap.
int readMemory(void *address, void *buffer, size_t size);
int writeMemory(void *address, const void *buffer, size_t size);

// True if readable mapping at call time.
bool isValidPointer(void *address);

#ifdef __cplusplus
}
#endif

#endif
