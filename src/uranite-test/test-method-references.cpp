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
