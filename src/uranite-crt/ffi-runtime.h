
//
// @author hxAri (hxari)
// @create 2026-12-21 00:00
// @github https://github.com/uranite-lang/uranite
//
// FFI runtime surface: dynamic loading, thread-safe error capture,
// typed errno access, and handle lifetime tracking.
//
// Uranite Copyright (c) 2025 - hxAri <hxari@proton.me>
// Uranite Licence under GNU General Public Licence v3
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// any later version.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#ifndef _URANITE_CRT_FFI_RUNTIME_H_
#define _URANITE_CRT_FFI_RUNTIME_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Opens a dynamic library.
 *
 * An empty or null path performs a self-process lookup (dlopen(NULL, flags)).
 *
 * @param libraryPath Null-terminated library path, or empty for the current process.
 * @param flags RTLD_* flags.
 * @return A tracked library handle, or zero on failure.
 */
int64_t uranite_dlopen( const char* libraryPath, int64_t flags );

/**
 * Resolves a symbol inside a tracked library handle.
 *
 * @param libraryHandle Handle returned by uranite_dlopen.
 * @param symbolName Null-terminated symbol name.
 * @return The symbol address, or zero on failure.
 */
int64_t uranite_dlsym( int64_t libraryHandle, const char* symbolName );

/**
 * Releases one reference to a tracked library handle.
 *
 * @param libraryHandle Handle returned by uranite_dlopen.
 * @return Zero on success, or -1 when the handle is unknown or already released.
 */
int64_t uranite_dlclose( int64_t libraryHandle );

/**
 * Returns the last dynamic-loader error captured on the calling thread.
 *
 * Never returns NULL; an empty string means no error is pending.
 *
 * @return Thread-local error message.
 */
const char* uranite_dlerror( void );

/**
 * Returns whether a handle is currently tracked as open.
 *
 * @param libraryHandle Handle to inspect.
 * @return One when the handle is tracked, zero otherwise.
 */
int64_t uranite_ffi_is_valid_handle( int64_t libraryHandle );

/**
 * Reads the calling thread's errno value.
 *
 * @return Current errno.
 */
int64_t uranite_ffi_get_errno( void );

/**
 * Writes the calling thread's errno value.
 *
 * @param errorNumber Value to store in errno.
 */
void uranite_ffi_set_errno( int64_t errorNumber );

#ifdef __cplusplus
}
#endif

#endif // end _URANITE_CRT_FFI_RUNTIME_H_
