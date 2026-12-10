//
// @author hxAri (hxari)
// @create 2026-12-09 00:00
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

#include <cstdio>
#include <cstdlib>
#include <fmt/format.h>
#include <fstream>
#include <gtest/gtest.h>
#include <string>

class NativeMethodDispatchTest : public ::testing::Test {

	protected:

		struct CompileResult {
			std::string output;
			int status;
		};

		std::string compiler;
		std::string temporary = "/tmp/uranite-test-native-method-dispatch";

		void SetUp() override {
			this->compiler = "./build/uranite";
			system( fmt::format( "mkdir -p {}", this->temporary ).c_str() );
		}

		void TearDown() override {
			system( fmt::format( "rm -rf {}", this->temporary ).c_str() );
		}

		void writeSource( const std::string& name, const std::string& code ) {
			std::ofstream file( fmt::format( "{}/{}", this->temporary, name ) );
			file << code;
		}

		CompileResult runCmd( const std::string& command ) {
			std::string output;
			char buffer[256];
			FILE* pipe = popen( command.c_str(), "r" );
			if( pipe == nullptr ) {
				return { "", 1 };
			}
			while( fgets( buffer, sizeof( buffer ), pipe ) != nullptr ) {
				output+= buffer;
			}
			int rawStatus = pclose( pipe );
			int status = WEXITSTATUS( rawStatus );
			return { output, status };
		}

		CompileResult compile( const std::string& name ) {
			std::string sourcePath( fmt::format( "{}/{}", this->temporary, name ) );
			std::string binaryPath( fmt::format( "{}/out", this->temporary ) );
			std::string command( fmt::format( "{} {} -o {} 2>&1", this->compiler, sourcePath, binaryPath ) );
			return this->runCmd( command );
		}

		CompileResult run() {
			return this->runCmd( fmt::format( "{}/out 2>&1", this->temporary ) );
		}

		CompileResult compileAndRun( const std::string& code ) {
			std::string filename( "test-native-method-dispatch.urn" );
			this->writeSource( filename, code );
			CompileResult compileResult = this->compile( filename );
			if( compileResult.status != 0 ) {
				return compileResult;
			}
			return this->run();
		}
};

TEST_F( NativeMethodDispatchTest, NativeStringIntrinsicStillWorks ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    String s = \"  HeLLo  \"\n"
		"    puts( s.trim() )\n"
		"    puts( s.toUpper() )\n"
		"    I64 n = s.trim().length()\n"
		"    puts( n.toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "HeLLo" ), std::string::npos );
	EXPECT_NE( result.output.find( "HELLO" ), std::string::npos );
	EXPECT_NE( result.output.find( "5" ), std::string::npos );
}

TEST_F( NativeMethodDispatchTest, NonNativeStringMethodCompilesAsNormalFunction ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public final class MyString extends String:\n"
		"    public function MyString( self, String v ) -> Void:\n"
		"        self.value = v\n"
		"    public function shout( self ) -> String:\n"
		"        String t = self.trim()\n"
		"        return t.toUpper()\n"
		"public function main() -> I32:\n"
		"    MyString s = new MyString( \"  abc  \" )\n"
		"    puts( s.shout() )\n"
		"    puts( s.trim() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "ABC" ), std::string::npos );
	EXPECT_NE( result.output.find( "abc" ), std::string::npos );
}

TEST_F( NativeMethodDispatchTest, NativePrimitiveIntrinsicsStillWork ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    I64 a = 7\n"
		"    I64 b = 3\n"
		"    puts( a.add( b ).toString() )\n"
		"    I32 cmp = a.compareTo( b )\n"
		"    puts( cmp.toString() )\n"
		"    Boolean t = True\n"
		"    puts( t.negate().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "10" ), std::string::npos );
	EXPECT_NE( result.output.find( "1" ), std::string::npos );
	EXPECT_NE( result.output.find( "False" ), std::string::npos );
}

TEST_F( NativeMethodDispatchTest, NonNativeScalarWrapperMethodsUseUnboxedSelf ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    I64 a = 42\n"
		"    puts( a.isEven().toString() )\n"
		"    F64 b = 2.5\n"
		"    puts( b.half().toString() )\n"
		"    Boolean t = True\n"
		"    puts( t.toInt().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "True" ), std::string::npos );
	EXPECT_NE( result.output.find( "1.25" ), std::string::npos );
	EXPECT_NE( result.output.find( "1" ), std::string::npos );
}

TEST_F( NativeMethodDispatchTest, NonNativeScalarMethodCanCallSiblingNativeAndChain ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.i64 import I64\n"
		"public function main() -> I32:\n"
		"    I64 a = 10\n"
		"    puts( a.doubleVal().isEven().toString() )\n"
		"    puts( a.toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "True" ), std::string::npos );
	EXPECT_NE( result.output.find( "10" ), std::string::npos );
}

TEST_F( NativeMethodDispatchTest, NonNativePureUraniteMethodOnStringWrapper ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public function main() -> I32:\n"
		"    String s = new String( \"hello\" )\n"
		"    puts( s.getValue() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "hello" ), std::string::npos );
}

TEST_F( NativeMethodDispatchTest, NonNativeValueWrapperMethodCompilesNormally ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.i64 import I64\n"
		"from uranite.language.f64 import F64\n"
		"public function main() -> I32:\n"
		"    I64 a = new I64( 5 )\n"
		"    I64 b = a.toI64()\n"
		"    puts( b.toString() )\n"
		"    F64 c = new F64( 2.5 )\n"
		"    F64 d = c.toF64()\n"
		"    puts( d.toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "5" ), std::string::npos );
	EXPECT_NE( result.output.find( "2.5" ), std::string::npos );
}
