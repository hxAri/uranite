//
// @author hxAri (hxari)
// @create 2026-12-06 20:58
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

class UnionOptionalInstanceofTest : public ::testing::Test {

	protected:

		struct CompileResult {
			std::string output;
			int status;
		};

		std::string compiler;
		std::string temporary = "/tmp/uranite-test-union-optional-instanceof";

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
			std::string filename( "test-union-optional-instanceof.urn" );
			this->writeSource( filename, code );
			CompileResult compileResult = this->compile( filename );
			if( compileResult.status != 0 ) {
				return compileResult;
			}
			return this->run();
		}
};

TEST_F( UnionOptionalInstanceofTest, UnionStringCallableI64Direct ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function takes( I64 value ) -> I64:\n"
		"    return value + 1\n"
		"public function main() -> I32:\n"
		"    Union<String, Callable<I64, <I64>>, I64> value = \"hello\"\n"
		"    if value instanceof String:\n"
		"        puts( \"string\" )\n"
		"    if value instanceof I64:\n"
		"        puts( \"i64-bad\" )\n"
		"    if value instanceof Callable<I64, <I64>>:\n"
		"        puts( \"callable-bad\" )\n"
		"    value = takes\n"
		"    if value instanceof Callable<I64, <I64>>:\n"
		"        puts( \"callable\" )\n"
		"    if value instanceof String:\n"
		"        puts( \"string-bad\" )\n"
		"    value = 42\n"
		"    if value instanceof I64:\n"
		"        puts( \"i64\" )\n"
		"    if value instanceof String:\n"
		"        puts( \"string-bad-2\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "string" ), std::string::npos );
	EXPECT_NE( result.output.find( "callable" ), std::string::npos );
	EXPECT_NE( result.output.find( "i64" ), std::string::npos );
	EXPECT_EQ( result.output.find( "bad" ), std::string::npos );
}

TEST_F( UnionOptionalInstanceofTest, UnionPolymorphicAnimal ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Animal:\n"
		"    public function Animal( self ) -> Void:\n"
		"        pass\n"
		"public class Dog extends Animal:\n"
		"    public function Dog( self ) -> Void:\n"
		"        pass\n"
		"public class Cat extends Animal:\n"
		"    public function Cat( self ) -> Void:\n"
		"        pass\n"
		"public function main() -> I32:\n"
		"    Union<Dog, Cat, I64> pet = new Dog()\n"
		"    if pet instanceof Animal:\n"
		"        puts( \"dog-animal\" )\n"
		"    if pet instanceof Dog:\n"
		"        puts( \"dog-dog\" )\n"
		"    if pet instanceof Cat:\n"
		"        puts( \"dog-cat-bad\" )\n"
		"    pet = new Cat()\n"
		"    if pet instanceof Animal:\n"
		"        puts( \"cat-animal\" )\n"
		"    if pet instanceof Cat:\n"
		"        puts( \"cat-cat\" )\n"
		"    pet = 9\n"
		"    if pet instanceof I64:\n"
		"        puts( \"i64\" )\n"
		"    if pet instanceof Animal:\n"
		"        puts( \"i64-animal-bad\" )\n"
		"    if Dog subclassof Animal:\n"
		"        puts( \"dog-subclass\" )\n"
		"    if Cat subclassof Animal:\n"
		"        puts( \"cat-subclass\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "dog-animal" ), std::string::npos );
	EXPECT_NE( result.output.find( "dog-dog" ), std::string::npos );
	EXPECT_NE( result.output.find( "cat-animal" ), std::string::npos );
	EXPECT_NE( result.output.find( "cat-cat" ), std::string::npos );
	EXPECT_NE( result.output.find( "i64" ), std::string::npos );
	EXPECT_NE( result.output.find( "dog-subclass" ), std::string::npos );
	EXPECT_NE( result.output.find( "cat-subclass" ), std::string::npos );
	EXPECT_EQ( result.output.find( "bad" ), std::string::npos );
}

TEST_F( UnionOptionalInstanceofTest, OptionalNoneAndPresent ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Animal:\n"
		"    public function Animal( self ) -> Void:\n"
		"        pass\n"
		"public class Dog extends Animal:\n"
		"    public function Dog( self ) -> Void:\n"
		"        pass\n"
		"public function main() -> I32:\n"
		"    ?String maybeString = None\n"
		"    if maybeString instanceof String:\n"
		"        puts( \"string-bad\" )\n"
		"    if maybeString instanceof NoneType:\n"
		"        puts( \"string-none\" )\n"
		"    maybeString = \"hi\"\n"
		"    if maybeString instanceof String:\n"
		"        puts( \"string-present\" )\n"
		"    ?I64 maybeInt = None\n"
		"    if maybeInt instanceof I64:\n"
		"        puts( \"i64-bad\" )\n"
		"    if maybeInt instanceof NoneType:\n"
		"        puts( \"i64-none\" )\n"
		"    maybeInt = 7\n"
		"    if maybeInt instanceof I64:\n"
		"        puts( \"i64-present\" )\n"
		"    ?Animal maybeAnimal = None\n"
		"    if maybeAnimal instanceof Animal:\n"
		"        puts( \"animal-bad\" )\n"
		"    if maybeAnimal instanceof NoneType:\n"
		"        puts( \"animal-none\" )\n"
		"    maybeAnimal = new Dog()\n"
		"    if maybeAnimal instanceof Animal:\n"
		"        puts( \"animal-present\" )\n"
		"    if maybeAnimal instanceof Dog:\n"
		"        puts( \"dog-present\" )\n"
		"    ?Union<String, I64> maybeUnion = None\n"
		"    if maybeUnion instanceof String:\n"
		"        puts( \"union-string-bad\" )\n"
		"    if maybeUnion instanceof I64:\n"
		"        puts( \"union-i64-bad\" )\n"
		"    if maybeUnion instanceof NoneType:\n"
		"        puts( \"union-none\" )\n"
		"    Union<String, I64> unionValue = \"x\"\n"
		"    maybeUnion = unionValue\n"
		"    if maybeUnion instanceof String:\n"
		"        puts( \"union-present-string\" )\n"
		"    if maybeUnion instanceof I64:\n"
		"        puts( \"union-present-i64-bad\" )\n"
		"    maybeUnion = 9\n"
		"    if maybeUnion instanceof I64:\n"
		"        puts( \"union-present-i64\" )\n"
		"    if maybeUnion instanceof String:\n"
		"        puts( \"union-present-string-bad\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "string-none" ), std::string::npos );
	EXPECT_NE( result.output.find( "string-present" ), std::string::npos );
	EXPECT_NE( result.output.find( "i64-none" ), std::string::npos );
	EXPECT_NE( result.output.find( "i64-present" ), std::string::npos );
	EXPECT_NE( result.output.find( "animal-none" ), std::string::npos );
	EXPECT_NE( result.output.find( "animal-present" ), std::string::npos );
	EXPECT_NE( result.output.find( "dog-present" ), std::string::npos );
	EXPECT_NE( result.output.find( "union-none" ), std::string::npos );
	EXPECT_NE( result.output.find( "union-present-string" ), std::string::npos );
	EXPECT_NE( result.output.find( "union-present-i64" ), std::string::npos );
	EXPECT_EQ( result.output.find( "bad" ), std::string::npos );
}

TEST_F( UnionOptionalInstanceofTest, UnionFromHashMap ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.hash-map import HashMap\n"
		"public function main() -> I32:\n"
		"    HashMap<String, Union<String, I64>> maps = new HashMap<String, Union<String, I64>>()\n"
		"    Union<String, I64> stringValue = \"world\"\n"
		"    Union<String, I64> intValue = 7\n"
		"    maps.put( \"s\", stringValue )\n"
		"    maps.put( \"n\", intValue )\n"
		"    Union<String, I64> fromMapS = maps.get( \"s\" )\n"
		"    Union<String, I64> fromMapN = maps.get( \"n\" )\n"
		"    if fromMapS instanceof String:\n"
		"        puts( \"map-string\" )\n"
		"    if fromMapS instanceof I64:\n"
		"        puts( \"map-string-bad\" )\n"
		"    if fromMapN instanceof I64:\n"
		"        puts( \"map-i64\" )\n"
		"    if fromMapN instanceof String:\n"
		"        puts( \"map-i64-bad\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "map-string" ), std::string::npos );
	EXPECT_NE( result.output.find( "map-i64" ), std::string::npos );
	EXPECT_EQ( result.output.find( "bad" ), std::string::npos );
}

TEST_F( UnionOptionalInstanceofTest, UnionStringCallableI64FromHashMap ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.hash-map import HashMap\n"
		"public function takes( I64 value ) -> I64:\n"
		"    return value + 1\n"
		"public function main() -> I32:\n"
		"    HashMap<String, Union<String, Callable<I64, <I64>>, I64>> maps = new HashMap<String, Union<String, Callable<I64, <I64>>, I64>>()\n"
		"    Union<String, Callable<I64, <I64>>, I64> stringValue = \"hello\"\n"
		"    Union<String, Callable<I64, <I64>>, I64> callableValue = takes\n"
		"    Union<String, Callable<I64, <I64>>, I64> intValue = 42\n"
		"    maps.put( \"s\", stringValue )\n"
		"    maps.put( \"c\", callableValue )\n"
		"    maps.put( \"n\", intValue )\n"
		"    Union<String, Callable<I64, <I64>>, I64> fromMapS = maps.get( \"s\" )\n"
		"    Union<String, Callable<I64, <I64>>, I64> fromMapC = maps.get( \"c\" )\n"
		"    Union<String, Callable<I64, <I64>>, I64> fromMapN = maps.get( \"n\" )\n"
		"    if fromMapS instanceof String:\n"
		"        puts( \"string\" )\n"
		"    if fromMapS instanceof I64:\n"
		"        puts( \"string-bad\" )\n"
		"    if fromMapC instanceof Callable<I64, <I64>>:\n"
		"        puts( \"callable\" )\n"
		"    if fromMapC instanceof String:\n"
		"        puts( \"callable-bad\" )\n"
		"    if fromMapN instanceof I64:\n"
		"        puts( \"i64\" )\n"
		"    if fromMapN instanceof Callable<I64, <I64>>:\n"
		"        puts( \"i64-bad\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "string" ), std::string::npos );
	EXPECT_NE( result.output.find( "callable" ), std::string::npos );
	EXPECT_NE( result.output.find( "i64" ), std::string::npos );
	EXPECT_EQ( result.output.find( "bad" ), std::string::npos );
}
