
//
// @author hxAri (hxari)
// @create 2025-02-24 15:15
// @github https://github.com/uranite-lang/uranite
//
// Dynamic loading FFI runtime: dlopen/dlsym/dlclose with thread-safe
// error capture, typed errno access, and handle lifetime tracking.
// Links with -ldl and -lpthread.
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

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#include "ffi-runtime.h"

#define URANITE_FFI_ERROR_CAPACITY 1024
#define URANITE_FFI_MAX_HANDLES 256

typedef struct UraniteFfiHandleRecord {
    int64_t handle;
    int64_t referenceCount;
} UraniteFfiHandleRecord;

static pthread_mutex_t uranite_ffi_mutex = PTHREAD_MUTEX_INITIALIZER;
static UraniteFfiHandleRecord uranite_ffi_handles[URANITE_FFI_MAX_HANDLES];
static int uranite_ffi_handle_count = 0;
static _Thread_local char uranite_ffi_error[URANITE_FFI_ERROR_CAPACITY];

static void uranite_ffi_clear_error( void ) {
    uranite_ffi_error[0] = '\0';
}

static void uranite_ffi_store_error( const char* message ) {
    if( message == NULL || message[0] == '\0' ) {
        uranite_ffi_clear_error();
        return;
    }
    snprintf( uranite_ffi_error, URANITE_FFI_ERROR_CAPACITY, "%s", message );
}

static void uranite_ffi_capture_error( void ) {
    uranite_ffi_store_error( dlerror() );
}

static int uranite_ffi_find_handle( int64_t handle ) {
    for( int handleIndex = 0; handleIndex < uranite_ffi_handle_count; handleIndex++ ) {
        if( uranite_ffi_handles[handleIndex].handle == handle ) {
            return handleIndex;
        }
    }
    return -1;
}

static void uranite_ffi_retain_handle( int64_t handle ) {
    int handleIndex = uranite_ffi_find_handle( handle );
    if( handleIndex >= 0 ) {
        uranite_ffi_handles[handleIndex].referenceCount++;
        return;
    }
    if( uranite_ffi_handle_count < URANITE_FFI_MAX_HANDLES ) {
        uranite_ffi_handles[uranite_ffi_handle_count].handle = handle;
        uranite_ffi_handles[uranite_ffi_handle_count].referenceCount = 1;
        uranite_ffi_handle_count++;
    }
}

static int uranite_ffi_release_handle( int64_t handle ) {
    int handleIndex = uranite_ffi_find_handle( handle );
    if( handleIndex < 0 ) {
        return -1;
    }
    uranite_ffi_handles[handleIndex].referenceCount--;
    if( uranite_ffi_handles[handleIndex].referenceCount <= 0 ) {
        uranite_ffi_handles[handleIndex] = uranite_ffi_handles[uranite_ffi_handle_count - 1];
        uranite_ffi_handle_count--;
    }
    return 0;
}

int64_t uranite_dlopen( const char* libraryPath, int64_t flags ) {
    const char* effectivePath = ( libraryPath != NULL && libraryPath[0] != '\0' ) ? libraryPath : NULL;
    pthread_mutex_lock( &uranite_ffi_mutex );
    ( void )dlerror();
    void* handle = dlopen( effectivePath, ( int )flags );
    if( handle == NULL ) {
        uranite_ffi_capture_error();
    }
    else {
        uranite_ffi_clear_error();
        uranite_ffi_retain_handle( ( int64_t )( intptr_t )handle );
    }
    pthread_mutex_unlock( &uranite_ffi_mutex );
    return ( int64_t )( intptr_t )handle;
}

int64_t uranite_dlsym( int64_t libraryHandle, const char* symbolName ) {
    pthread_mutex_lock( &uranite_ffi_mutex );
    if( uranite_ffi_find_handle( libraryHandle ) < 0 ) {
        uranite_ffi_store_error( "invalid or closed library handle" );
        pthread_mutex_unlock( &uranite_ffi_mutex );
        return 0;
    }
    ( void )dlerror();
    void* symbol = dlsym( ( void* )( intptr_t )libraryHandle, symbolName );
    if( symbol == NULL ) {
        uranite_ffi_capture_error();
    }
    else {
        uranite_ffi_clear_error();
    }
    pthread_mutex_unlock( &uranite_ffi_mutex );
    return ( int64_t )( intptr_t )symbol;
}

int64_t uranite_dlclose( int64_t libraryHandle ) {
    pthread_mutex_lock( &uranite_ffi_mutex );
    if( uranite_ffi_find_handle( libraryHandle ) < 0 ) {
        uranite_ffi_store_error( "invalid or already closed library handle" );
        pthread_mutex_unlock( &uranite_ffi_mutex );
        return -1;
    }
    ( void )dlerror();
    int closeStatus = dlclose( ( void* )( intptr_t )libraryHandle );
    if( closeStatus != 0 ) {
        uranite_ffi_capture_error();
    }
    else {
        uranite_ffi_clear_error();
    }
    uranite_ffi_release_handle( libraryHandle );
    pthread_mutex_unlock( &uranite_ffi_mutex );
    return ( int64_t )closeStatus;
}

const char* uranite_dlerror( void ) {
    return uranite_ffi_error;
}

int64_t uranite_ffi_is_valid_handle( int64_t libraryHandle ) {
    pthread_mutex_lock( &uranite_ffi_mutex );
    int handleIndex = uranite_ffi_find_handle( libraryHandle );
    pthread_mutex_unlock( &uranite_ffi_mutex );
    return handleIndex >= 0 ? 1 : 0;
}

int64_t uranite_ffi_get_errno( void ) {
    return ( int64_t )errno;
}

void uranite_ffi_set_errno( int64_t errorNumber ) {
    errno = ( int )errorNumber;
}
