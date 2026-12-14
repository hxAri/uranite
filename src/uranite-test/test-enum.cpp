//
// @author hxAri (hxari)
// @create 2026-12-13 00:00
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

/**
 * @class EnumTest
 * @brief End-to-end tests for enum method analysis, self typing, and backed values.
 */
class EnumTest : public ::testing::Test {

	protected:

		struct CompileResult {
			std::string output;
			int status;
		};

		std::string compiler;
		std::string temporary = "/tmp/uranite-test-enum";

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
			std::string filename( "test-enum.urn" );
			this->writeSource( filename, code );
			CompileResult compileResult = this->compile( filename );
			if( compileResult.status != 0 ) {
				return compileResult;
			}
			return this->run();
		}
};

TEST_F( EnumTest, MethodSelfNameAndValueAtDiscriminantZero ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public enum Color backed I64:\n"
		"    unit Alpha 0\n"
		"    unit Beta 1\n"
		"    public function nameOf( self ) -> String:\n"
		"        return self.name\n"
		"    public function valueOf( self ) -> I64:\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    puts( Color.Alpha.nameOf() )\n"
		"    puts( Color.Alpha.valueOf().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "Alpha" ), std::string::npos );
	EXPECT_EQ( result.output.find( "None" ), std::string::npos );
	EXPECT_NE( result.output.find( "0" ), std::string::npos );
}

TEST_F( EnumTest, MethodSelfNameAndValueAtNonZeroDiscriminant ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public enum Color backed I64:\n"
		"    unit Alpha 0\n"
		"    unit Beta 1\n"
		"    public function nameOf( self ) -> String:\n"
		"        return self.name\n"
		"    public function valueOf( self ) -> I64:\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    puts( Color.Beta.nameOf() )\n"
		"    puts( Color.Beta.valueOf().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "Beta" ), std::string::npos );
	EXPECT_NE( result.output.find( "1" ), std::string::npos );
}

TEST_F( EnumTest, VariantMethodSelfName ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public enum Color backed I64:\n"
		"    unit Alpha 0:\n"
		"        override function describe( self ) -> String:\n"
		"            return \"alpha:\" + self.name\n"
		"    unit Beta 1:\n"
		"        override function describe( self ) -> String:\n"
		"            return \"beta:\" + self.name\n"
		"    public function describe( self ) -> String:\n"
		"        return \"unknown\"\n"
		"public function main() -> I32:\n"
		"    puts( Color.Alpha.describe() )\n"
		"    puts( Color.Beta.describe() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "alpha:Alpha" ), std::string::npos );
	EXPECT_NE( result.output.find( "beta:Beta" ), std::string::npos );
}

TEST_F( EnumTest, BackedEnumNegativeValueDirectAndSelf ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public enum Zone backed I64:\n"
		"    unit UTC 0\n"
		"    unit EST -18000\n"
		"    public function offset( self ) -> I64:\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    puts( Zone.EST.value.toString() )\n"
		"    puts( Zone.EST.offset().toString() )\n"
		"    puts( Zone.EST.name )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "-18000" ), std::string::npos );
	EXPECT_NE( result.output.find( "EST" ), std::string::npos );
}

TEST_F( EnumTest, UnbackedEnumNameAndValue ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public enum Direction:\n"
		"    unit North\n"
		"    unit South\n"
		"    public function label( self ) -> String:\n"
		"        return self.name\n"
		"    public function ordinal( self ) -> I32:\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    puts( Direction.South.label() )\n"
		"    puts( Direction.South.ordinal().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "South" ), std::string::npos );
	EXPECT_NE( result.output.find( "1" ), std::string::npos );
}

TEST_F( EnumTest, SemanticErrorUndefinedIdentifierInEnumMethod ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public enum Broken:\n"
		"    unit Only\n"
		"    public function bad( self ) -> I64:\n"
		"        return undefinedIdentifier\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "undefined identifier" ), std::string::npos );
}

TEST_F( EnumTest, SemanticErrorWrongReturnTypeInEnumMethod ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public enum Broken:\n"
		"    unit Only\n"
		"    public function wrongReturn( self ) -> I64:\n"
		"        return \"not an integer\"\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "return type mismatch" ), std::string::npos );
}
