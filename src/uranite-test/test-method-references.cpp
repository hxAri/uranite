//
// @author hxAri (hxari)
// @create 2026-12-11 00:00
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

class MethodReferenceTest : public ::testing::Test {

	protected:

		struct CompileResult {
			std::string output;
			int status;
		};

		std::string compiler;
		std::string temporary = "/tmp/uranite-test-method-references";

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
			std::string filename( "test-method-references.urn" );
			this->writeSource( filename, code );
			CompileResult compileResult = this->compile( filename );
			if( compileResult.status != 0 ) {
				return compileResult;
			}
			return this->run();
		}

		std::string emitIr( const std::string& code ) {
			std::string filename( "test-method-references.urn" );
			this->writeSource( filename, code );
			std::string sourcePath( fmt::format( "{}/{}", this->temporary, filename ) );
			std::string irPath( fmt::format( "{}/out.ll", this->temporary ) );
			std::string command( fmt::format( "{} --emit-llvm {} -o {} 2>&1", this->compiler, sourcePath, irPath ) );
			this->runCmd( command );
			std::ifstream irFile( irPath );
			std::string content;
			content.assign( std::istreambuf_iterator<char>( irFile ), std::istreambuf_iterator<char>() );
			return content;
		}

		int countMatches( const std::string& text, const std::string& needle ) {
			int matchCount = 0;
			size_t searchPosition = 0;
			while( true ) {
				size_t foundPosition = text.find( needle, searchPosition );
				if( foundPosition == std::string::npos ) {
					break;
				}
				matchCount = matchCount + 1;
				searchPosition = foundPosition + needle.size();
			}
			return matchCount;
		}
};

TEST_F( MethodReferenceTest, StaticMethodReferenceAsCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class MathHelper:\n"
		"    public static function add( I64 a, I64 b ) -> I64:\n"
		"        return a + b\n"
		"public function apply( Callable<I64, <I64, I64>> op, I64 a, I64 b ) -> I64:\n"
		"    return op( a, b )\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <I64, I64>> fn = MathHelper.add\n"
		"    puts( fn( 2, 3 ).toString() )\n"
		"    puts( apply( MathHelper.add, 4, 5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "5" ), std::string::npos );
	EXPECT_NE( result.output.find( "9" ), std::string::npos );
}

TEST_F( MethodReferenceTest, BoundInstanceMethodReferenceNoArgs ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public class Greeter:\n"
		"    public String name\n"
		"    public function Greeter( self, String name ) -> Void:\n"
		"        self.name = name\n"
		"    public function greet( self ) -> String:\n"
		"        return self.name\n"
		"public function run( Callable<String, <>> fn ) -> String:\n"
		"    return fn()\n"
		"public function main() -> I32:\n"
		"    Greeter g = new Greeter( \"uranite\" )\n"
		"    Callable<String, <>> fn = g.greet\n"
		"    puts( fn() )\n"
		"    puts( run( g.greet ) )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "uranite" ), std::string::npos );
}

TEST_F( MethodReferenceTest, BoundInstanceMethodReferenceWithArgs ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Adder:\n"
		"    public I64 base\n"
		"    public function Adder( self, I64 base ) -> Void:\n"
		"        self.base = base\n"
		"    public function add( self, I64 value ) -> I64:\n"
		"        return self.base + value\n"
		"public function main() -> I32:\n"
		"    Adder a = new Adder( 10 )\n"
		"    Callable<I64, <I64>> fn = a.add\n"
		"    puts( fn( 5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "15" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NonStaticMethodOnTypeNameIsError ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public class Foo:\n"
		"    public function bar( self ) -> Void:\n"
		"        return\n"
		"public function main() -> I32:\n"
		"    Callable<Void, <>> fn = Foo.bar\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
}

TEST_F( MethodReferenceTest, MultiInstanceIsolationNoClobbering ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function getValue( self ) -> I64:\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    Counter a = new Counter( 10 )\n"
		"    Counter b = new Counter( 20 )\n"
		"    Callable<I64, <>> getA = a.getValue\n"
		"    Callable<I64, <>> getB = b.getValue\n"
		"    puts( getA().toString() )\n"
		"    puts( getB().toString() )\n"
		"    puts( getA().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "10" ), std::string::npos );
	EXPECT_NE( result.output.find( "20" ), std::string::npos );
}

TEST_F( MethodReferenceTest, EscapingReturnedBoundMethodReference ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function getValue( self ) -> I64:\n"
		"        return self.value\n"
		"public function makeGetter( I64 value ) -> Callable<I64, <>>:\n"
		"    Counter c = new Counter( value )\n"
		"    return c.getValue\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <>> f = makeGetter( 42 )\n"
		"    puts( f().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "42" ), std::string::npos );
}

TEST_F( MethodReferenceTest, PolymorphicMultiInstanceDispatch ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public class Base:\n"
		"    public function Base( self ) -> Void:\n"
		"        return\n"
		"    public virtual function describe( self ) -> String:\n"
		"        return \"base\"\n"
		"public class DerivedA extends Base:\n"
		"    public function DerivedA( self ) -> Void:\n"
		"        return\n"
		"    public override function describe( self ) -> String:\n"
		"        return \"A\"\n"
		"public class DerivedB extends Base:\n"
		"    public function DerivedB( self ) -> Void:\n"
		"        return\n"
		"    public override function describe( self ) -> String:\n"
		"        return \"B\"\n"
		"public function main() -> I32:\n"
		"    Base b1 = new DerivedA()\n"
		"    Base b2 = new DerivedB()\n"
		"    Callable<String, <>> f1 = b1.describe\n"
		"    Callable<String, <>> f2 = b2.describe\n"
		"    puts( f1() )\n"
		"    puts( f2() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "A" ), std::string::npos );
	EXPECT_NE( result.output.find( "B" ), std::string::npos );
}

TEST_F( MethodReferenceTest, PrimitiveWrapperStringMultiValueIsolation ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public function main() -> I32:\n"
		"    Callable<String, <>> t1 = \"  foo  \".trim\n"
		"    Callable<String, <>> t2 = \"  bar  \".trim\n"
		"    puts( t1() )\n"
		"    puts( t2() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "foo" ), std::string::npos );
	EXPECT_NE( result.output.find( "bar" ), std::string::npos );
}

TEST_F( MethodReferenceTest, InteroperabilityStaticLambdaAndBound ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Box:\n"
		"    public I64 value\n"
		"    public function Box( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function get( self ) -> I64:\n"
		"        return self.value\n"
		"public class Math:\n"
		"    public static function one() -> I64:\n"
		"        return 1\n"
		"public function run( Callable<I64, <>> f ) -> I64:\n"
		"    return f()\n"
		"public function main() -> I32:\n"
		"    Box b = new Box( 7 )\n"
		"    Callable<I64, <>> f1 = Math.one\n"
		"    Callable<I64, <>> f2 = b.get\n"
		"    puts( run( f1 ).toString() )\n"
		"    puts( run( f2 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "1" ), std::string::npos );
	EXPECT_NE( result.output.find( "7" ), std::string::npos );
}

TEST_F( MethodReferenceTest, PrimitiveWrapperIntMultiValueIsolation ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    I64 a = 42\n"
		"    I64 b = 7\n"
		"    Callable<Boolean, <>> fa = a.isEven\n"
		"    Callable<Boolean, <>> fb = b.isEven\n"
		"    puts( fa().toString() )\n"
		"    puts( fb().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "True" ), std::string::npos );
	EXPECT_NE( result.output.find( "False" ), std::string::npos );
}

TEST_F( MethodReferenceTest, OverloadedTargetTypingSelectsMatchingOverload ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public class Overloaded:\n"
		"    public function Overloaded( self ) -> Void:\n"
		"        return\n"
		"    public function pick( self ) -> String:\n"
		"        return \"zero\"\n"
		"    public function pick( self, String label ) -> String:\n"
		"        return label\n"
		"public function main() -> I32:\n"
		"    Overloaded instance = new Overloaded()\n"
		"    Callable<String, <String>> withLabel = instance.pick\n"
		"    puts( withLabel( \"chosen\" ) )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "chosen" ), std::string::npos );
}

TEST_F( MethodReferenceTest, SignatureMismatchIsError ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public class Holder:\n"
		"    public function Holder( self ) -> Void:\n"
		"        return\n"
		"    public function ping( self ) -> Void:\n"
		"        return\n"
		"public function main() -> I32:\n"
		"    Holder holder = new Holder()\n"
		"    Callable<Void, <I64>> wrong = holder.ping\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
}

TEST_F( MethodReferenceTest, AmbiguousOverloadWithoutTargetIsError ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.language.string import String\n"
		"public class Overloaded:\n"
		"    public function Overloaded( self ) -> Void:\n"
		"        return\n"
		"    public function fire( self ) -> Void:\n"
		"        return\n"
		"    public function fire( self, String label ) -> Void:\n"
		"        return\n"
		"public function main() -> I32:\n"
		"    Overloaded instance = new Overloaded()\n"
		"    instance.fire\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "ambiguous method reference" ), std::string::npos );
}

TEST_F( MethodReferenceTest, InterfaceBoundMethodReferenceDispatches ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public interface Describer:\n"
		"    function describe( self ) -> String\n"
		"public class Implementation implements Describer:\n"
		"    public function Implementation( self ) -> Void:\n"
		"        return\n"
		"    public function describe( self ) -> String:\n"
		"        return \"implementation\"\n"
		"public function main() -> I32:\n"
		"    Describer target = new Implementation()\n"
		"    Callable<String, <>> callback = target.describe\n"
		"    puts( callback() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "implementation" ), std::string::npos );
}

TEST_F( MethodReferenceTest, StructBoundMethodReference ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public struct Point:\n"
		"    public I64 x\n"
		"    public function Point( self, I64 x ) -> Void:\n"
		"        self.x = x\n"
		"    public function magnitude( self ) -> I64:\n"
		"        return self.x\n"
		"public function main() -> I32:\n"
		"    Point point = new Point( 5 )\n"
		"    Callable<I64, <>> callback = point.magnitude\n"
		"    puts( callback().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "5" ), std::string::npos );
}

TEST_F( MethodReferenceTest, EnumBoundMethodReference ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public enum Signal:\n"
		"    unit Green\n"
		"    unit Red\n"
		"    public function describe( self ) -> String:\n"
		"        return \"signal\"\n"
		"public function main() -> I32:\n"
		"    Signal value = Signal.Green\n"
		"    Callable<String, <>> callback = value.describe\n"
		"    puts( callback() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "signal" ), std::string::npos );
}

TEST_F( MethodReferenceTest, CallableInvocationInInitializerAndReceiverPosition ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public function main() -> I32:\n"
		"    String padded = \"  padded  \"\n"
		"    Callable<String, <>> trim = padded.trim\n"
		"    String trimmed = trim()\n"
		"    puts( trimmed )\n"
		"    puts( trim().length().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "padded" ), std::string::npos );
	EXPECT_NE( result.output.find( "6" ), std::string::npos );
}

TEST_F( MethodReferenceTest, TemporaryReceiverBoundMethodReference ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public function main() -> I32:\n"
		"    Callable<String, <>> trim = \"  foo  \".trim\n"
		"    String trimmed = trim()\n"
		"    puts( trimmed )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "foo" ), std::string::npos );
}

TEST_F( MethodReferenceTest, VariadicMethodReferenceSignatureAccepted ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.collection.args import Args\n"
		"from uranite.collection.kwargs import Kwargs\n"
		"from uranite.language.string import String\n"
		"public class Emitter:\n"
		"    public function Emitter( self ) -> Void:\n"
		"        return\n"
		"    public function emit( self, String label, I64 values[], String options{} ) -> Void:\n"
		"        return\n"
		"public function main() -> I32:\n"
		"    Emitter emitter = new Emitter()\n"
		"    Callable<Void, <String, Args<I64>, Kwargs<String>>> callback = emitter.emit\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
}

TEST_F( MethodReferenceTest, MultiInstanceInterleavedIncBoundRefs ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function inc( self ) -> I64:\n"
		"        self.value = self.value + 1\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    Counter a = new Counter( 10 )\n"
		"    Counter b = new Counter( 100 )\n"
		"    Callable<I64, <>> fa = a.inc\n"
		"    Callable<I64, <>> fb = b.inc\n"
		"    puts( fa().toString() )\n"
		"    puts( fb().toString() )\n"
		"    puts( fa().toString() )\n"
		"    puts( fb().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "11\n101\n12\n102" ), std::string::npos );
}

TEST_F( MethodReferenceTest, CollectionOfBoundRefs ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.array-list import ArrayList\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function getValue( self ) -> I64:\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    Counter a = new Counter( 10 )\n"
		"    Counter b = new Counter( 100 )\n"
		"    ArrayList<Callable<I64, <>>> refs = new ArrayList<Callable<I64, <>>>()\n"
		"    refs.add( a.getValue )\n"
		"    refs.add( b.getValue )\n"
		"    Callable<I64, <>> first = refs.get( 0 )\n"
		"    Callable<I64, <>> second = refs.get( 1 )\n"
		"    puts( second().toString() )\n"
		"    puts( first().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "100\n10" ), std::string::npos );
}

TEST_F( MethodReferenceTest, EscapingBoundRefsFromLoop ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.array-list import ArrayList\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function getValue( self ) -> I64:\n"
		"        return self.value\n"
		"public function collect( ArrayList<Callable<I64, <>>> refs ) -> Void:\n"
		"    I64 index = 0\n"
		"    while index < 3:\n"
		"        Counter c = new Counter( index * 10 )\n"
		"        refs.add( c.getValue )\n"
		"        index = index + 1\n"
		"public function main() -> I32:\n"
		"    ArrayList<Callable<I64, <>>> refs = new ArrayList<Callable<I64, <>>>()\n"
		"    collect( refs )\n"
		"    Callable<I64, <>> r0 = refs.get( 0 )\n"
		"    Callable<I64, <>> r2 = refs.get( 2 )\n"
		"    puts( r2().toString() )\n"
		"    puts( r0().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "20\n0" ), std::string::npos );
}

TEST_F( MethodReferenceTest, InterfaceMultiInstanceDispatch ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public interface Describer:\n"
		"    function describe( self ) -> String\n"
		"public class Alpha implements Describer:\n"
		"    public function Alpha( self ) -> Void:\n"
		"        return\n"
		"    public function describe( self ) -> String:\n"
		"        return \"alpha\"\n"
		"public class Beta implements Describer:\n"
		"    public function Beta( self ) -> Void:\n"
		"        return\n"
		"    public function describe( self ) -> String:\n"
		"        return \"beta\"\n"
		"public function main() -> I32:\n"
		"    Describer d1 = new Alpha()\n"
		"    Describer d2 = new Beta()\n"
		"    Callable<String, <>> f1 = d1.describe\n"
		"    Callable<String, <>> f2 = d2.describe\n"
		"    puts( f2() )\n"
		"    puts( f1() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "beta\nalpha" ), std::string::npos );
}

TEST_F( MethodReferenceTest, MultiRefOnSameObject ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.language.string import String\n"
		"public class Suite:\n"
		"    public function Suite( self ) -> Void:\n"
		"        return\n"
		"    public function caseA( self ) -> String:\n"
		"        return \"A\"\n"
		"    public function caseB( self ) -> String:\n"
		"        return \"B\"\n"
		"    public function add( self, String name, Callable<String, <>> fn ) -> Void:\n"
		"        puts( name )\n"
		"        puts( fn() )\n"
		"public function main() -> I32:\n"
		"    Suite suite = new Suite()\n"
		"    suite.add( \"a\", suite.caseA )\n"
		"    suite.add( \"b\", suite.caseB )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "a\nA\nb\nB" ), std::string::npos );
}

TEST_F( MethodReferenceTest, CapturingLambdaIsolation ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    I64 first = 100\n"
		"    Callable<I64, <I64>> lamFirst = lambda I64 x: x + first\n"
		"    I64 second = 5\n"
		"    Callable<I64, <I64>> lamSecond = lambda I64 x: x + second\n"
		"    puts( lamFirst( 1 ).toString() )\n"
		"    puts( lamSecond( 1 ).toString() )\n"
		"    puts( lamFirst( 2 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "101\n6\n102" ), std::string::npos );
}

TEST_F( MethodReferenceTest, RecursiveCapturingLambdaViaHolder ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class FnHolder:\n"
		"    public Callable<I64, <I64>> fn\n"
		"    public I64 base\n"
		"    public function FnHolder( self, I64 base ) -> Void:\n"
		"        self.base = base\n"
		"public function descend( FnHolder holder, I64 n ) -> I64:\n"
		"    if n <= 1:\n"
		"        return holder.base\n"
		"    return n * holder.fn( n - 1 )\n"
		"public function main() -> I32:\n"
		"    FnHolder first = new FnHolder( 1 )\n"
		"    first.fn = lambda I64 n: descend( first, n )\n"
		"    FnHolder second = new FnHolder( 2 )\n"
		"    second.fn = lambda I64 n: descend( second, n )\n"
		"    puts( first.fn( 5 ).toString() )\n"
		"    puts( second.fn( 3 ).toString() )\n"
		"    puts( first.fn( 4 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "120\n12\n24" ), std::string::npos );
}

TEST_F( MethodReferenceTest, PrimitiveReceiversAndFloatCaptures ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    F64 fv = 8.0\n"
		"    Callable<F64, <>> halfRef = fv.half\n"
		"    puts( halfRef().toString() )\n"
		"    F32 f32v = 3.5\n"
		"    Callable<F32, <>> f32Ref = f32v.toF32\n"
		"    puts( f32Ref().toString() )\n"
		"    Boolean flag = True\n"
		"    Callable<I64, <>> flagRef = flag.toInt\n"
		"    puts( flagRef().toString() )\n"
		"    F64 fbase = 2.5\n"
		"    Callable<F64, <F64>> flam = lambda F64 x: x + fbase\n"
		"    puts( flam( 1.5 ).toString() )\n"
		"    F32 f32base = 1.25\n"
		"    Callable<F32, <F32>> f32lam = lambda F32 x: f32base\n"
		"    puts( f32lam( 2.75 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "4\n3.5\n1\n4\n1.25" ), std::string::npos );
}

TEST_F( MethodReferenceTest, CallableStructRoundTrip ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public struct Point:\n"
		"    public I64 x\n"
		"    public function Point( self, I64 x ) -> Void:\n"
		"        self.x = x\n"
		"public function getX( Point p ) -> I64:\n"
		"    return p.x\n"
		"public function main() -> I32:\n"
		"    Callable<Point, <Point>> identity = lambda Point p: p\n"
		"    Callable<I64, <Point>> gx = getX\n"
		"    Point pt = new Point( 42 )\n"
		"    puts( identity( pt ).x.toString() )\n"
		"    puts( gx( pt ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "42\n42" ), std::string::npos );
}

TEST_F( MethodReferenceTest, VariadicArgsKwargsRuntimeInvoke ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.args import Args\n"
		"from uranite.collection.kwargs import Kwargs\n"
		"from uranite.memory.memory import Memory\n"
		"from uranite.language.string import String\n"
		"public class Emitter:\n"
		"    public function Emitter( self ) -> Void:\n"
		"        return\n"
		"    public function emit( self, String label, I64 values[], String options{} ) -> I64:\n"
		"        I64 sum = 0\n"
		"        for I64 v in values:\n"
		"            sum = sum + v\n"
		"        puts( label )\n"
		"        return sum\n"
		"public function main() -> I32:\n"
		"    Emitter emitter = new Emitter()\n"
		"    Callable<I64, <String, Args<I64>, Kwargs<String>>> cb = emitter.emit\n"
		"    Memory<I64> buf = new Memory<I64>( 3 )\n"
		"    buf.set( 0, 1 )\n"
		"    buf.set( 1, 2 )\n"
		"    buf.set( 2, 3 )\n"
		"    Args<I64> av = new Args<I64>( buf, 3 )\n"
		"    Memory<String> keys = new Memory<String>( 1 )\n"
		"    Memory<String> vals = new Memory<String>( 1 )\n"
		"    keys.set( 0, \"mode\" )\n"
		"    vals.set( 0, \"fast\" )\n"
		"    Kwargs<String> kv = new Kwargs<String>( keys, vals, 1 )\n"
		"    puts( cb( \"lbl\", av, kv ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "lbl\n6" ), std::string::npos );
}

TEST_F( MethodReferenceTest, CallableThrowThroughTryCatchFinally ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.errors.error import Error\n"
		"public class Boom:\n"
		"    public function Boom( self ) -> Void:\n"
		"        return\n"
		"    public function explode( self ) -> I64:\n"
		"        raise new Error( \"kaboom\" )\n"
		"public function main() -> I32:\n"
		"    Boom boom = new Boom()\n"
		"    Callable<I64, <>> fn = boom.explode\n"
		"    I64 finallyCount = 0\n"
		"    try:\n"
		"        fn()\n"
		"    except as e:\n"
		"        puts( \"caught\" )\n"
		"    finally:\n"
		"        finallyCount = finallyCount + 1\n"
		"    puts( finallyCount.toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "caught\n1" ), std::string::npos );
}

TEST_F( MethodReferenceTest, SchedulerSpawnGuardsCoroutineAndFiber ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.concurrent.coroutine.scheduler import CoroutineScheduler, SchedulerError\n"
		"from uranite.concurrent.fiber.scheduler import FiberScheduler\n"
		"from uranite.concurrent.fiber.fiber import FiberError\n"
		"public function worker() -> I64:\n"
		"    return 7\n"
		"public function main() -> I32:\n"
		"    CoroutineScheduler cs = new CoroutineScheduler()\n"
		"    puts( cs.spawn( worker ).toString() )\n"
		"    I64 seed = 9\n"
		"    Callable<I64, <>> cap = lambda: seed\n"
		"    Boolean caught = False\n"
		"    try:\n"
		"        cs.spawn( cap )\n"
		"    except SchedulerError as e:\n"
		"        caught = True\n"
		"        puts( e.getMessage() )\n"
		"    puts( caught.toString() )\n"
		"    Callable<I64, <>> nullFn = None as Callable<I64, <>>\n"
		"    caught = False\n"
		"    try:\n"
		"        cs.spawn( nullFn )\n"
		"    except SchedulerError as e:\n"
		"        caught = True\n"
		"        puts( e.getMessage() )\n"
		"    puts( caught.toString() )\n"
		"    cs.destroy()\n"
		"    FiberScheduler fs = new FiberScheduler()\n"
		"    puts( fs.spawn( worker ).toString() )\n"
		"    Callable<I64, <>> cap2 = lambda: seed\n"
		"    caught = False\n"
		"    try:\n"
		"        fs.spawn( cap2 )\n"
		"    except FiberError as e:\n"
		"        caught = True\n"
		"        puts( e.getMessage() )\n"
		"    puts( caught.toString() )\n"
		"    Callable<I64, <>> nullFn2 = None as Callable<I64, <>>\n"
		"    caught = False\n"
		"    try:\n"
		"        fs.spawn( nullFn2 )\n"
		"    except FiberError as e:\n"
		"        caught = True\n"
		"        puts( e.getMessage() )\n"
		"    puts( caught.toString() )\n"
		"    fs.destroy()\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot spawn capturing callable" ), std::string::npos );
	EXPECT_NE( result.output.find( "cannot spawn null callable" ), std::string::npos );
	EXPECT_NE( result.output.find( "True" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NullCallableTrap ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <>> nullFn = None as Callable<I64, <>>\n"
		"    puts( nullFn().toString() )\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "fatal: called null Callable" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NullCallableTrapInsideTryFinally ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <>> nullFn = None as Callable<I64, <>>\n"
		"    try:\n"
		"        puts( nullFn().toString() )\n"
		"    finally:\n"
		"        puts( \"finally\" )\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "fatal: called null Callable" ), std::string::npos );
}

TEST_F( MethodReferenceTest, ZeroAllocRodataCellIr ) {
	std::string irText = this->emitIr(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class MathHelper:\n"
		"    public static function one() -> I64:\n"
		"        return 1\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <>> fn = MathHelper.one\n"
		"    puts( fn().toString() )\n"
		"    return 0\n"
	);
	EXPECT_NE( irText.size(), 0u );
	EXPECT_NE( irText.find( "_UR_closure." ), std::string::npos );
	EXPECT_NE( irText.find( "internal constant { ptr, ptr }" ), std::string::npos );
	EXPECT_NE( irText.find( "ptr null }" ), std::string::npos );
}

TEST_F( MethodReferenceTest, EmittedIrHygiene ) {
	std::string irText = this->emitIr(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function getValue( self ) -> I64:\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    Counter c = new Counter( 3 )\n"
		"    Callable<I64, <>> bound = c.getValue\n"
		"    puts( bound().toString() )\n"
		"    F64 fbase = 2.5\n"
		"    Callable<F64, <F64>> flam = lambda F64 x: x + fbase\n"
		"    puts( flam( 1.5 ).toString() )\n"
		"    F32 f32base = 1.25\n"
		"    Callable<F32, <F32>> f32lam = lambda F32 x: f32base\n"
		"    puts( f32lam( 2.75 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_NE( irText.size(), 0u );
	EXPECT_EQ( this->countMatches( irText, ".wrap" ), 0 );
	EXPECT_EQ( this->countMatches( irText, ".cap.__recv" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "_UR_lambda_0.cap" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "_UR_lambda_1.cap" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast ptr to float" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast ptr to double" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast float to ptr" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast double to ptr" ), 0 );
	EXPECT_NE( irText.find( "closure.capture.block" ), std::string::npos );
	EXPECT_NE( irText.find( "bitcast double" ), std::string::npos );
	EXPECT_NE( irText.find( "bitcast float" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeI64AsCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    I64 addr = 1234\n"
		"    Callable<I64, <>> fn = addr as Callable<I64, <>>\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeRuntimeFunctionParamAsCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function convert( function() -> I64 f ) -> I32:\n"
		"    Callable<I64, <>> fn = f\n"
		"    return 0\n"
		"public function main() -> I32:\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot assign" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeFunctionCastResultAsCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function worker() -> I64:\n"
		"    return 1\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <>> fn = worker as function() -> I64 as Callable<I64, <>>\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeExternDeclAssignedToCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"extern function puts2( String s ) -> Void\n"
		"public function main() -> I32:\n"
		"    Callable<Void, <String>> fn = puts2\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot assign" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeExternDeclCastToCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"extern function puts2( String s ) -> Void\n"
		"public function main() -> I32:\n"
		"    Callable<Void, <String>> fn = puts2 as Callable<Void, <String>>\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeCallableToFunctionCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <>> fn = lambda: 1\n"
		"    I64 raw = fn as function() -> I64\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast Callable" ), std::string::npos );
}

TEST_F( MethodReferenceTest, Residual1BoundRefsInterleavedWithTwoCapturingLambdas ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.array-list import ArrayList\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function inc( self ) -> I64:\n"
		"        self.value = self.value + 1\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    Counter a = new Counter( 10 )\n"
		"    Counter b = new Counter( 100 )\n"
		"    Callable<I64, <>> fa = a.inc\n"
		"    Callable<I64, <>> fb = b.inc\n"
		"    puts( fa().toString() )\n"
		"    puts( fb().toString() )\n"
		"    ArrayList<Callable<I64, <>>> refs = new ArrayList<Callable<I64, <>>>()\n"
		"    refs.add( fa )\n"
		"    refs.add( fb )\n"
		"    Callable<I64, <>> g0 = refs.get( 0 )\n"
		"    Callable<I64, <>> g1 = refs.get( 1 )\n"
		"    puts( g0().toString() )\n"
		"    puts( g1().toString() )\n"
		"    I64 base = 5\n"
		"    Callable<I64, <I64>> lam = lambda I64 x: x + base\n"
		"    puts( lam( 10 ).toString() )\n"
		"    F64 fbase = 2.5\n"
		"    Callable<F64, <F64>> flam = lambda F64 x: x + fbase\n"
		"    puts( flam( 1.5 ).toString() )\n"
		"    puts( g0().toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "11\n101\n12\n102\n15\n4\n13" ), std::string::npos );
}

TEST_F( MethodReferenceTest, Residual1IrHasNoDirectLocalCallableCall ) {
	std::string irText = this->emitIr(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.array-list import ArrayList\n"
		"public class Counter:\n"
		"    public I64 value\n"
		"    public function Counter( self, I64 value ) -> Void:\n"
		"        self.value = value\n"
		"    public function inc( self ) -> I64:\n"
		"        self.value = self.value + 1\n"
		"        return self.value\n"
		"public function main() -> I32:\n"
		"    Counter a = new Counter( 10 )\n"
		"    Callable<I64, <>> fa = a.inc\n"
		"    puts( fa().toString() )\n"
		"    ArrayList<Callable<I64, <>>> refs = new ArrayList<Callable<I64, <>>>()\n"
		"    refs.add( fa )\n"
		"    I64 base = 5\n"
		"    Callable<I64, <I64>> lam = lambda I64 x: x + base\n"
		"    puts( lam( 10 ).toString() )\n"
		"    F64 fbase = 2.5\n"
		"    Callable<F64, <F64>> flam = lambda F64 x: x + fbase\n"
		"    puts( flam( 1.5 ).toString() )\n"
		"    Callable<I64, <>> g0 = refs.get( 0 )\n"
		"    puts( g0().toString() )\n"
		"    return 0\n"
	);
	EXPECT_NE( irText.size(), 0u );
	EXPECT_EQ( this->countMatches( irText, "call i64 @fa(" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "declare i64 @fa(" ), 0 );
	EXPECT_NE( irText.find( "icmp eq ptr" ), std::string::npos );
	EXPECT_NE( irText.find( "callable.fn" ), std::string::npos );
	EXPECT_NE( irText.find( "callable.env" ), std::string::npos );
	EXPECT_EQ( this->countMatches( irText, "bitcast ptr to float" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast ptr to double" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast float to ptr" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast double to ptr" ), 0 );
}

TEST_F( MethodReferenceTest, Residual2F32CapturingLambdaInferredFloatReturn ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    F32 cap = 1.25\n"
		"    Callable<F32, <F32>> lam = lambda F32 x: x + cap\n"
		"    puts( lam( 2.75 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "4" ), std::string::npos );
	std::string irText = this->emitIr(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    F32 cap = 1.25\n"
		"    Callable<F32, <F32>> lam = lambda F32 x: x + cap\n"
		"    puts( lam( 2.75 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_NE( irText.find( "define float @_UR_lambda_" ), std::string::npos );
	EXPECT_EQ( irText.find( "define double @_UR_lambda_0(float" ), std::string::npos );
	EXPECT_EQ( this->countMatches( irText, "bitcast ptr to float" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast float to ptr" ), 0 );
}

TEST_F( MethodReferenceTest, Residual2MixedAndExplicitFloatConversions ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function widen( F32 v ) -> F64:\n"
		"    return v\n"
		"public function narrow( F64 v ) -> F32:\n"
		"    return v\n"
		"public function mixed( F32 a, F64 b ) -> F64:\n"
		"    return a + b\n"
		"public function main() -> I32:\n"
		"    F32 x = 2.75\n"
		"    F32 y = 1.25\n"
		"    puts( widen( x + y ).toString() )\n"
		"    puts( narrow( 9.5 ).toString() )\n"
		"    puts( mixed( x, 0.5 ).toString() )\n"
		"    F64 wide = x + y\n"
		"    puts( wide.toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "4\n9.5\n3.25\n4" ), std::string::npos );
	std::string irText = this->emitIr(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function mixed( F32 a, F64 b ) -> F64:\n"
		"    return a + b\n"
		"public function main() -> I32:\n"
		"    F32 x = 2.75\n"
		"    puts( mixed( x, 0.5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_NE( irText.find( "define double" ), std::string::npos );
	EXPECT_NE( irText.find( ".mixed" ), std::string::npos );
	EXPECT_EQ( this->countMatches( irText, "bitcast ptr to double" ), 0 );
	EXPECT_EQ( this->countMatches( irText, "bitcast double to ptr" ), 0 );
}

TEST_F( MethodReferenceTest, NegativeCallableToExternAssign ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    Callable<I64, <>> fn = lambda: 1\n"
		"    extern function() -> I64 raw = fn\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot assign" ), std::string::npos );
}
TEST_F( MethodReferenceTest, UnionCallableNarrowCastFromCapturingLambda ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    I64 base = 10\n"
		"    Union<Callable<I64,<I64>>, I64, String> box = lambda I64 n: n + base\n"
		"    if box instanceof Callable<I64,<I64>>:\n"
		"        Callable<I64,<I64>> cb = box as Callable<I64,<I64>>\n"
		"        puts( cb( 5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "15" ), std::string::npos );
}

TEST_F( MethodReferenceTest, UnionCallableNarrowCastFromBoundMethod ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public class Greeter:\n"
		"    public I64 base\n"
		"    public function Greeter( self, I64 base ) -> Void:\n"
		"        self.base = base\n"
		"    public function add( self, I64 value ) -> I64:\n"
		"        return self.base + value\n"
		"public function main() -> I32:\n"
		"    Greeter greeter = new Greeter( 100 )\n"
		"    Union<Callable<I64,<I64>>, I64, String> box = greeter.add\n"
		"    if box instanceof Callable<I64,<I64>>:\n"
		"        Callable<I64,<I64>> cb = box as Callable<I64,<I64>>\n"
		"        puts( cb( 5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "105" ), std::string::npos );
}

TEST_F( MethodReferenceTest, OptionalCallableNarrowCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    ?Callable<I64,<I64>> maybe = None\n"
		"    maybe = lambda I64 n: n * 2\n"
		"    Callable<I64,<I64>> cb = maybe as Callable<I64,<I64>>\n"
		"    puts( cb( 21 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "42" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeUnionWithoutCallableCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    Union<I64, String> box = 5\n"
		"    Callable<I64, <I64>> cb = box as Callable<I64, <I64>>\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast value of type" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeUnionWithExternFunctionCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    Union<extern function( I64 ) -> I64, I64> box = 5\n"
		"    Callable<I64, <I64>> cb = box as Callable<I64, <I64>>\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast value of type" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeUnionWithIncompatibleCallableCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    Union<Callable<String, <>>, I64> box = 5\n"
		"    Callable<I64, <I64>> cb = box as Callable<I64, <I64>>\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast value of type" ), std::string::npos );
}

TEST_F( MethodReferenceTest, UnionCallableNarrowCastUnboxesClosureCell ) {
	std::string irText = this->emitIr(
		"package test\n"
		"public function main() -> I32:\n"
		"    Union<Callable<I64,<I64>>, I64, String> box = lambda I64 n: n + 1\n"
		"    if box instanceof Callable<I64,<I64>>:\n"
		"        Callable<I64,<I64>> cb = box as Callable<I64,<I64>>\n"
		"        I64 result = cb( 5 )\n"
		"    return 0\n"
	);
	EXPECT_NE( irText.size(), 0u );
	EXPECT_NE( irText.find( "union.unpack.payload" ), std::string::npos );
	EXPECT_NE( irText.find( "callable.fn" ), std::string::npos );
	EXPECT_NE( irText.find( "callable.env" ), std::string::npos );
}
TEST_F( MethodReferenceTest, UnionCallableNarrowCastFromHashMap ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"from uranite.collection.hash-map import HashMap\n"
		"public class Greeter:\n"
		"    public I64 base\n"
		"    public function Greeter( self, I64 base ) -> Void:\n"
		"        self.base = base\n"
		"    public function add( self, I64 value ) -> I64:\n"
		"        return self.base + value\n"
		"public function main() -> I32:\n"
		"    I64 base = 10\n"
		"    HashMap<String, Union<Callable<I64,<I64>>, I64, String>> definitions = new HashMap<String, Union<Callable<I64,<I64>>, I64, String>>()\n"
		"    definitions.put( \"lambda\", lambda I64 n: n + base )\n"
		"    Greeter greeter = new Greeter( 100 )\n"
		"    definitions.put( \"method\", greeter.add )\n"
		"    Union<Callable<I64,<I64>>, I64, String> box = definitions.get( \"lambda\" )\n"
		"    if box instanceof Callable<I64,<I64>>:\n"
		"        Callable<I64,<I64>> cb = box as Callable<I64,<I64>>\n"
		"        puts( cb( 5 ).toString() )\n"
		"    Union<Callable<I64,<I64>>, I64, String> box2 = definitions.get( \"method\" )\n"
		"    if box2 instanceof Callable<I64,<I64>>:\n"
		"        Callable<I64,<I64>> cb2 = box2 as Callable<I64,<I64>>\n"
		"        puts( cb2( 5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "15" ), std::string::npos );
	EXPECT_NE( result.output.find( "105" ), std::string::npos );
}
TEST_F( MethodReferenceTest, NegativeUnionAssignedToCallableWithoutAs ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    Union<Callable<I64,<I64>>, I64, String> box = lambda I64 n: n + 1\n"
		"    Callable<I64, <I64>> cb = box\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot assign value of type" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeUnionPassedToCallableParameter ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function apply( Callable<I64, <I64>> cb ) -> I64:\n"
		"    return cb( 5 )\n"
		"public function main() -> I32:\n"
		"    Union<Callable<I64,<I64>>, I64, String> box = lambda I64 n: n + 1\n"
		"    I64 r = apply( box )\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "argument type mismatch" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeUnionReturnedAsCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function make() -> Callable<I64, <I64>>:\n"
		"    Union<Callable<I64,<I64>>, I64, String> box = lambda I64 n: n + 1\n"
		"    return box\n"
	);
	EXPECT_NE( result.status, 0 );
}

TEST_F( MethodReferenceTest, NegativeOptionalCallableAssignedToCallable ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    ?Callable<I64, <I64>> maybe = lambda I64 n: n * 2\n"
		"    Callable<I64, <I64>> cb = maybe\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot assign value of type" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NegativeUnionWithOptionalMemberAsCallableCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    Union<?I64, String> box = 5\n"
		"    Callable<I64, <I64>> cb = box as Callable<I64, <I64>>\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "cannot cast value of type" ), std::string::npos );
}

TEST_F( MethodReferenceTest, UnionWithOptionalCallableAsCallableCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    Union<?Callable<I64,<I64>>, I64> box = 5\n"
		"    box = lambda I64 n: n + 1\n"
		"    Callable<I64, <I64>> cb = box as Callable<I64, <I64>>\n"
		"    puts( cb( 5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "6" ), std::string::npos );
}

TEST_F( MethodReferenceTest, NestedUnionAsCallableCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import puts\n"
		"public function main() -> I32:\n"
		"    Union<Union<Callable<I64,<I64>>, I64>, String> box = 5\n"
		"    box = lambda I64 n: n + 1\n"
		"    Callable<I64, <I64>> cb = box as Callable<I64, <I64>>\n"
		"    puts( cb( 5 ).toString() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "6" ), std::string::npos );
}

TEST_F( MethodReferenceTest, OptionalCallableNoneAsCallableCast ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"public function main() -> I32:\n"
		"    ?Callable<I64, <I64>> maybe = None\n"
		"    Callable<I64, <I64>> cb = maybe as Callable<I64, <I64>>\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
}
