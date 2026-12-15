//
// @author hxAri (hxari)
// @create 2026-12-15 00:00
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
 * @class TryFinallyTest
 * @brief End-to-end tests for the try/catch/finally cleanup state machine.
 */
class TryFinallyTest : public ::testing::Test {

	protected:

		struct CompileResult {
			std::string output;
			int status;
		};

		std::string compiler;
		std::string temporary = "/tmp/uranite-test-try-finally";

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
			std::string filename( "test-try-finally.urn" );
			this->writeSource( filename, code );
			CompileResult compileResult = this->compile( filename );
			if( compileResult.status != 0 ) {
				return compileResult;
			}
			return this->run();
		}

		static size_t countOccurrences( const std::string& haystack, const std::string& needle ) {
			size_t count = 0;
			size_t position = haystack.find( needle );
			while( position != std::string::npos ) {
				count++;
				position = haystack.find( needle, position + needle.size() );
			}
			return count;
		}

};

TEST_F( TryFinallyTest, FinallyRunsAndExceptionPropagatesToOuterCatch ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        try:\n"
		"            boom()\n"
		"            putsln( \"NO THROW\" )\n"
		"        finally:\n"
		"            putsln( \"finally\" )\n"
		"        putsln( \"NO THROW AFTER\" )\n"
		"    except as e:\n"
		"        putsln( \"caught\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "finally" ), std::string::npos );
	EXPECT_NE( result.output.find( "caught" ), std::string::npos );
	EXPECT_EQ( result.output.find( "NO THROW" ), std::string::npos );
}

TEST_F( TryFinallyTest, FinallyRunsBeforeUncaughtPropagation ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        boom()\n"
		"    finally:\n"
		"        putsln( \"finally\" )\n"
		"    putsln( \"NO THROW\" )\n"
		"    return 0\n"
	);
	EXPECT_NE( result.status, 0 );
	EXPECT_NE( result.output.find( "finally" ), std::string::npos );
	EXPECT_EQ( result.output.find( "NO THROW" ), std::string::npos );
}

TEST_F( TryFinallyTest, CatchTypeMismatchRunsFinallyBeforePropagation ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors import Error\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        try:\n"
		"            boom()\n"
		"        except Error as e:\n"
		"            putsln( \"WRONG HANDLER\" )\n"
		"        finally:\n"
		"            putsln( \"finally\" )\n"
		"        putsln( \"NO THROW AFTER\" )\n"
		"    except as e:\n"
		"        putsln( \"outer caught\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "finally" ), std::string::npos );
	EXPECT_NE( result.output.find( "outer caught" ), std::string::npos );
	EXPECT_EQ( result.output.find( "WRONG HANDLER" ), std::string::npos );
	EXPECT_EQ( result.output.find( "NO THROW AFTER" ), std::string::npos );
}

TEST_F( TryFinallyTest, CatchRaisingNewExceptionRunsFinallyOnce ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        try:\n"
		"            boom()\n"
		"        except as e:\n"
		"            putsln( \"inner caught\" )\n"
		"            raise new Exception( \"second\" )\n"
		"        finally:\n"
		"            putsln( \"finally\" )\n"
		"        putsln( \"NO THROW AFTER\" )\n"
		"    except as e:\n"
		"        putsln( \"outer caught\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_EQ( countOccurrences( result.output, "finally" ), static_cast<size_t>( 1 ) );
	EXPECT_NE( result.output.find( "inner caught" ), std::string::npos );
	EXPECT_NE( result.output.find( "outer caught" ), std::string::npos );
	EXPECT_EQ( result.output.find( "NO THROW AFTER" ), std::string::npos );
}

TEST_F( TryFinallyTest, CatchRethrowRunsFinallyOnce ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        try:\n"
		"            boom()\n"
		"        except as e:\n"
		"            putsln( \"inner caught\" )\n"
		"            raise e\n"
		"        finally:\n"
		"            putsln( \"finally\" )\n"
		"    except as e:\n"
		"        putsln( \"outer caught\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_EQ( countOccurrences( result.output, "finally" ), static_cast<size_t>( 1 ) );
	EXPECT_NE( result.output.find( "outer caught" ), std::string::npos );
}

TEST_F( TryFinallyTest, NestedFinallyRunsInnerThenOuterOnRaise ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        try:\n"
		"            try:\n"
		"                boom()\n"
		"            finally:\n"
		"                putsln( \"inner finally\" )\n"
		"        finally:\n"
		"            putsln( \"outer finally\" )\n"
		"        putsln( \"NO THROW\" )\n"
		"    except as e:\n"
		"        putsln( \"caught\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	size_t innerPosition = result.output.find( "inner finally" );
	size_t outerPosition = result.output.find( "outer finally" );
	EXPECT_NE( innerPosition, std::string::npos );
	EXPECT_NE( outerPosition, std::string::npos );
	EXPECT_LT( innerPosition, outerPosition );
	EXPECT_NE( result.output.find( "caught" ), std::string::npos );
	EXPECT_EQ( result.output.find( "NO THROW" ), std::string::npos );
}

TEST_F( TryFinallyTest, NestedFinallyRunsInnerThenOuterOnReturn ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import putsln\n"
		"public function nestedReturn() -> I64:\n"
		"    try:\n"
		"        try:\n"
		"            return 7\n"
		"        finally:\n"
		"            putsln( \"inner finally\" )\n"
		"    finally:\n"
		"        putsln( \"outer finally\" )\n"
		"public function main() -> I32:\n"
		"    putsln( \"value\", nestedReturn() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	size_t innerPosition = result.output.find( "inner finally" );
	size_t outerPosition = result.output.find( "outer finally" );
	EXPECT_NE( innerPosition, std::string::npos );
	EXPECT_NE( outerPosition, std::string::npos );
	EXPECT_LT( innerPosition, outerPosition );
	EXPECT_NE( result.output.find( "7" ), std::string::npos );
}

TEST_F( TryFinallyTest, ReturnBreakContinueRunFinally ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import putsln\n"
		"public function main() -> I32:\n"
		"    I64 total = 0\n"
		"    for I64 i in 0...5:\n"
		"        try:\n"
		"            if i == 1:\n"
		"                continue\n"
		"            if i == 3:\n"
		"                break\n"
		"            total = total + i\n"
		"        finally:\n"
		"            putsln( \"finally\", i )\n"
		"    putsln( \"total\", total )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "finally 0" ), std::string::npos );
	EXPECT_NE( result.output.find( "finally 1" ), std::string::npos );
	EXPECT_NE( result.output.find( "finally 2" ), std::string::npos );
	EXPECT_NE( result.output.find( "finally 3" ), std::string::npos );
	EXPECT_EQ( result.output.find( "finally 4" ), std::string::npos );
	EXPECT_NE( result.output.find( "total 2" ), std::string::npos );
}

TEST_F( TryFinallyTest, BreakInsideLoopDoesNotRunOuterFinallyPrematurely ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import putsln\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        for I64 i in 0...5:\n"
		"            if i == 2:\n"
		"                break\n"
		"            putsln( \"loop\", i )\n"
		"        putsln( \"after loop\" )\n"
		"    finally:\n"
		"        putsln( \"outer finally\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	size_t afterLoopPosition = result.output.find( "after loop" );
	size_t outerFinallyPosition = result.output.find( "outer finally" );
	EXPECT_NE( afterLoopPosition, std::string::npos );
	EXPECT_NE( outerFinallyPosition, std::string::npos );
	EXPECT_LT( afterLoopPosition, outerFinallyPosition );
	EXPECT_NE( result.output.find( "loop 0" ), std::string::npos );
	EXPECT_NE( result.output.find( "loop 1" ), std::string::npos );
	EXPECT_EQ( result.output.find( "loop 2" ), std::string::npos );
}

TEST_F( TryFinallyTest, ReturnInsideFinallyOverridesPendingReturn ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import putsln\n"
		"public function overridden() -> I64:\n"
		"    try:\n"
		"        return 1\n"
		"    finally:\n"
		"        return 2\n"
		"public function main() -> I32:\n"
		"    putsln( \"value\", overridden() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "value 2" ), std::string::npos );
}

TEST_F( TryFinallyTest, RaiseInsideFinallyOverridesPendingException ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function overridden() -> Void:\n"
		"    try:\n"
		"        boom()\n"
		"    finally:\n"
		"        raise new Exception( \"from finally\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        overridden()\n"
		"    except as e:\n"
		"        putsln( \"caught\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_NE( result.output.find( "caught" ), std::string::npos );
}

TEST_F( TryFinallyTest, NormalCompletionRunsFinallyOnceAndContinues ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.io.console import putsln\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        putsln( \"body\" )\n"
		"    finally:\n"
		"        putsln( \"finally\" )\n"
		"    putsln( \"after\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_EQ( countOccurrences( result.output, "finally" ), static_cast<size_t>( 1 ) );
	size_t bodyPosition = result.output.find( "body" );
	size_t finallyPosition = result.output.find( "finally" );
	size_t afterPosition = result.output.find( "after" );
	EXPECT_NE( bodyPosition, std::string::npos );
	EXPECT_NE( finallyPosition, std::string::npos );
	EXPECT_NE( afterPosition, std::string::npos );
	EXPECT_LT( bodyPosition, finallyPosition );
	EXPECT_LT( finallyPosition, afterPosition );
}

TEST_F( TryFinallyTest, CrossFunctionFinallyPropagatesToCallerCatch ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors import Error\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Error( \"boom\" )\n"
		"public function wrapper() -> Void:\n"
		"    try:\n"
		"        boom()\n"
		"    finally:\n"
		"        putsln( \"finally ran\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        wrapper()\n"
		"        putsln( \"NO THROW\" )\n"
		"    except Error as e:\n"
		"        putsln( \"CAUGHT: \" + e.getMessage() )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_EQ( result.output, "finally ran\nCAUGHT: boom\n" );
}

TEST_F( TryFinallyTest, MultiHopCrossFunctionFinallyPropagation ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors import Error\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Error( \"boom\" )\n"
		"public function innerWrapper() -> Void:\n"
		"    try:\n"
		"        boom()\n"
		"    finally:\n"
		"        putsln( \"inner finally\" )\n"
		"public function outerWrapper() -> Void:\n"
		"    try:\n"
		"        innerWrapper()\n"
		"    finally:\n"
		"        putsln( \"outer finally\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        outerWrapper()\n"
		"        putsln( \"NO THROW\" )\n"
		"    except Error as e:\n"
		"        putsln( \"CAUGHT\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_EQ( result.output, "inner finally\nouter finally\nCAUGHT\n" );
}

TEST_F( TryFinallyTest, CrossFunctionCatchRaiseWithFinally ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors import Error\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Error( \"boom\" )\n"
		"public function wrapper() -> Void:\n"
		"    try:\n"
		"        boom()\n"
		"    except as e:\n"
		"        putsln( \"inner caught\" )\n"
		"        raise new Error( \"second\" )\n"
		"    finally:\n"
		"        putsln( \"wrapper finally\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        wrapper()\n"
		"        putsln( \"NO THROW\" )\n"
		"    except Error as e:\n"
		"        putsln( \"CAUGHT SECOND\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_EQ( result.output, "inner caught\nwrapper finally\nCAUGHT SECOND\n" );
}

TEST_F( TryFinallyTest, CrossFunctionCatchTypeMismatchWithFinally ) {
	CompileResult result = this->compileAndRun(
		"package test\n"
		"from uranite.errors import Error\n"
		"from uranite.errors.exception import Exception\n"
		"from uranite.io.console import putsln\n"
		"public function boom() -> Void:\n"
		"    raise new Exception( \"boom\" )\n"
		"public function wrapper() -> Void:\n"
		"    try:\n"
		"        boom()\n"
		"    except Error as e:\n"
		"        putsln( \"WRONG HANDLER\" )\n"
		"    finally:\n"
		"        putsln( \"wrapper finally\" )\n"
		"public function main() -> I32:\n"
		"    try:\n"
		"        wrapper()\n"
		"        putsln( \"NO THROW\" )\n"
		"    except as e:\n"
		"        putsln( \"CAUGHT\" )\n"
		"    return 0\n"
	);
	EXPECT_EQ( result.status, 0 );
	EXPECT_EQ( result.output, "wrapper finally\nCAUGHT\n" );
}
