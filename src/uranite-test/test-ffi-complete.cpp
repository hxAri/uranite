
//
// @author hxAri (hxari)
// @create 2026-12-21 00:00
// @github https://github.com/uranite-lang/uranite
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

#include <cerrno>
#include <cstdint>
#include <dlfcn.h>
#include <gtest/gtest.h>
#include <string>

#include "uranite-crt/ffi-runtime.h"

class FfiCompleteTest : public ::testing::Test {

	protected:

		const std::string libraryPath = "./build/liburanite-ffi-test.so";

		void SetUp() override {
			uranite_ffi_set_errno( 0 );
		}

		int64_t openFixtureLibrary( int64_t flags ) {
			int64_t handle = uranite_dlopen( this->libraryPath.c_str(), flags );
			EXPECT_NE( handle, 0 ) << uranite_dlerror();
			return handle;
		}

		int64_t lookupFixtureSymbol( int64_t handle, const std::string& symbolName ) {
			int64_t symbolAddress = uranite_dlsym( handle, symbolName.c_str() );
			EXPECT_NE( symbolAddress, 0 ) << uranite_dlerror();
			return symbolAddress;
		}

};

TEST_F( FfiCompleteTest, LoadsWithNowAndCallsFunction ) {
	int64_t handle = this->openFixtureLibrary( RTLD_NOW | RTLD_LOCAL );
	ASSERT_NE( handle, 0 );
	EXPECT_EQ( uranite_ffi_is_valid_handle( handle ), 1 );
	int64_t symbolAddress = this->lookupFixtureSymbol( handle, "ffi_test_add_i32" );
	ASSERT_NE( symbolAddress, 0 );
	typedef int32_t ( *AddFunction )( int32_t, int32_t );
	AddFunction addFunction = reinterpret_cast<AddFunction>( static_cast<intptr_t>( symbolAddress ) );
	EXPECT_EQ( addFunction( 20, 22 ), 42 );
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
	EXPECT_EQ( uranite_ffi_is_valid_handle( handle ), 0 );
}

TEST_F( FfiCompleteTest, LoadsWithLazyAndCallsFloatingPointFunction ) {
	int64_t handle = this->openFixtureLibrary( RTLD_LAZY | RTLD_LOCAL );
	ASSERT_NE( handle, 0 );
	int64_t symbolAddress = this->lookupFixtureSymbol( handle, "ffi_test_scale_f64" );
	ASSERT_NE( symbolAddress, 0 );
	typedef double ( *ScaleFunction )( double, double );
	ScaleFunction scaleFunction = reinterpret_cast<ScaleFunction>( static_cast<intptr_t>( symbolAddress ) );
	EXPECT_DOUBLE_EQ( scaleFunction( 2.5, 4.0 ), 10.0 );
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
}

TEST_F( FfiCompleteTest, SelfProcessLookupWithNullPath ) {
	int64_t handle = uranite_dlopen( "", RTLD_NOW );
	ASSERT_NE( handle, 0 ) << uranite_dlerror();
	EXPECT_NE( uranite_dlsym( handle, "malloc" ), 0 );
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
}

TEST_F( FfiCompleteTest, ReadsAndWritesExportedGlobalData ) {
	int64_t handle = this->openFixtureLibrary( RTLD_NOW | RTLD_LOCAL );
	ASSERT_NE( handle, 0 );
	int64_t counterAddress = this->lookupFixtureSymbol( handle, "ffi_test_global_counter" );
	ASSERT_NE( counterAddress, 0 );
	int32_t* counterPointer = reinterpret_cast<int32_t*>( static_cast<intptr_t>( counterAddress ) );
	EXPECT_EQ( *counterPointer, 5 );
	*counterPointer = 9;
	int64_t readAddress = this->lookupFixtureSymbol( handle, "ffi_test_read_counter" );
	ASSERT_NE( readAddress, 0 );
	typedef int32_t ( *ReadFunction )( void );
	ReadFunction readFunction = reinterpret_cast<ReadFunction>( static_cast<intptr_t>( readAddress ) );
	EXPECT_EQ( readFunction(), 9 );
	*counterPointer = 5;
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
}

TEST_F( FfiCompleteTest, MissingLibraryReportsErrorMessage ) {
	int64_t handle = uranite_dlopen( "/tmp/opencode/uranite-missing-ffi-library.so", RTLD_NOW );
	EXPECT_EQ( handle, 0 );
	EXPECT_FALSE( std::string( uranite_dlerror() ).empty() );
}

TEST_F( FfiCompleteTest, MissingSymbolReportsErrorMessage ) {
	int64_t handle = this->openFixtureLibrary( RTLD_NOW | RTLD_LOCAL );
	ASSERT_NE( handle, 0 );
	int64_t symbolAddress = uranite_dlsym( handle, "uranite_ffi_symbol_that_does_not_exist" );
	EXPECT_EQ( symbolAddress, 0 );
	std::string errorMessage( uranite_dlerror() );
	EXPECT_FALSE( errorMessage.empty() );
	EXPECT_NE( errorMessage.find( "uranite_ffi_symbol_that_does_not_exist" ), std::string::npos );
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
}

TEST_F( FfiCompleteTest, DoubleCloseAndInvalidHandleAreGuarded ) {
	int64_t handle = this->openFixtureLibrary( RTLD_NOW | RTLD_LOCAL );
	ASSERT_NE( handle, 0 );
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
	EXPECT_EQ( uranite_dlclose( handle ), -1 );
	EXPECT_FALSE( std::string( uranite_dlerror() ).empty() );
	EXPECT_EQ( uranite_dlclose( 12345 ), -1 );
	EXPECT_EQ( uranite_ffi_is_valid_handle( 12345 ), 0 );
}

TEST_F( FfiCompleteTest, VariadicFixtureMixesPromotedArguments ) {
	int64_t handle = this->openFixtureLibrary( RTLD_NOW | RTLD_LOCAL );
	ASSERT_NE( handle, 0 );
	int64_t symbolAddress = this->lookupFixtureSymbol( handle, "ffi_test_variadic_mix" );
	ASSERT_NE( symbolAddress, 0 );
	typedef int64_t ( *VariadicFunction )( int32_t, ... );
	VariadicFunction mixFunction = reinterpret_cast<VariadicFunction>( static_cast<intptr_t>( symbolAddress ) );
	int64_t total = mixFunction( 2, 5, 60000, 1.5, 2.5, "abc", "de" );
	EXPECT_EQ( total, 60013 );
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
}

TEST_F( FfiCompleteTest, ErrnoRoundTripAndFailingCall ) {
	uranite_ffi_set_errno( EINVAL );
	EXPECT_EQ( uranite_ffi_get_errno(), EINVAL );
	int64_t handle = this->openFixtureLibrary( RTLD_NOW | RTLD_LOCAL );
	ASSERT_NE( handle, 0 );
	int64_t symbolAddress = this->lookupFixtureSymbol( handle, "ffi_test_set_errno_and_fail" );
	ASSERT_NE( symbolAddress, 0 );
	typedef int32_t ( *FailFunction )( void );
	FailFunction failFunction = reinterpret_cast<FailFunction>( static_cast<intptr_t>( symbolAddress ) );
	uranite_ffi_set_errno( 0 );
	EXPECT_EQ( failFunction(), -1 );
	EXPECT_EQ( uranite_ffi_get_errno(), ENOENT );
	EXPECT_EQ( uranite_dlclose( handle ), 0 );
}
