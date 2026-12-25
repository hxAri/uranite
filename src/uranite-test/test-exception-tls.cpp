//
// @author hxAri (hxari)
// @create 2026-12-25 00:00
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
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fmt/format.h>
#include <fstream>
#include <gtest/gtest.h>
#include <pthread.h>
#include <string>
#include <thread>
#include <vector>

#include "exception-runtime.h"

/**
 * @class ExceptionTlsTest
 * @brief Thread-local shadow-stack tests for the exception runtime.
 */
class ExceptionTlsTest : public ::testing::Test {

	protected:

		struct CommandResult {
			std::string output;
			int status;
		};

		struct ForeignWorkerContext {
			int64_t workerIndex;
			int64_t failures;
		};

		std::string temporary = "/tmp/uranite-test-exception-tls";

		void SetUp() override {
			system( fmt::format( "mkdir -p {}", this->temporary ).c_str() );
		}

		void TearDown() override {
			system( fmt::format( "rm -rf {}", this->temporary ).c_str() );
		}

		CommandResult runCommand( const std::string& command ) {
			std::string output;
			char buffer[256];
			FILE* pipe = popen( command.c_str(), "r" );
			if( pipe == nullptr ) {
				return { "", 1 };
			}
			while( fgets( buffer, sizeof( buffer ), pipe ) != nullptr ) {
				output += buffer;
			}
			int rawStatus = pclose( pipe );
			int status = WEXITSTATUS( rawStatus );
			return { output, status };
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

		static void* foreignWorkerMain( void* argument ) {
			ForeignWorkerContext* context = (ForeignWorkerContext*)argument;
			int64_t failures = 0;
			if( __uranite_get_frame_depth() != 0 ) {
				failures++;
			}
			const char* candidates[] = { "ExceptionTlsForeignError" };
			char messageBuffer[64];
			snprintf( messageBuffer, sizeof( messageBuffer ), "foreign-error-%ld", (long)context->workerIndex );
			UraniteException* simulated = (UraniteException*)malloc( sizeof( UraniteException ) );
			memset( simulated, 0, sizeof( UraniteException ) );
			simulated->uraniteObject = messageBuffer;
			simulated->typeName = candidates[0];
			int64_t savedDepth = __uranite_get_frame_depth();
			__uranite_push_frame( "foreign.urn", 10 + context->workerIndex, 1, "foreignOuter" );
			__uranite_push_frame( "foreign.urn", 20 + context->workerIndex, 2, "foreignInner" );
			if( __uranite_get_frame_depth() != savedDepth + 2 ) {
				failures++;
			}
			UraniteStackFrame* inner = __uranite_get_frame_at( savedDepth + 1 );
			if( inner == nullptr || inner->line != 20 + context->workerIndex ) {
				failures++;
			}
			__uranite_restore_frames_to( savedDepth );
			if( __uranite_get_frame_depth() != savedDepth ) {
				failures++;
			}
			if( __uranite_begin_catch( simulated ) != messageBuffer ) {
				failures++;
			}
			if( __uranite_exception_matches_any( simulated, candidates, 1 ) != 1 ) {
				failures++;
			}
			__uranite_end_catch( simulated );
			__uranite_pop_frame();
			context->failures = failures;
			return nullptr;
		}

};

TEST_F( ExceptionTlsTest, ShadowStackIsolationUnderContention ) {
	__uranite_restore_frames_to( 0 );
	constexpr int64_t threadCount = 8;
	constexpr int64_t iterations = 10000;
	std::vector<std::string> functionNames;
	std::vector<std::string> fileNames;
	for( int64_t workerIndex = 0; workerIndex < threadCount; workerIndex++ ) {
		functionNames.push_back( fmt::format( "workerFunction{}", workerIndex ) );
		fileNames.push_back( fmt::format( "worker-file-{}.urn", workerIndex ) );
	}
	std::vector<int64_t> failures( (size_t)threadCount, 0 );
	std::vector<std::thread> threads;
	for( int64_t workerIndex = 0; workerIndex < threadCount; workerIndex++ ) {
		threads.emplace_back( [&, workerIndex]() {
			int64_t localFailures = 0;
			for( int64_t iteration = 0; iteration < iterations; iteration++ ) {
				int64_t markerLine = 1000 * ( workerIndex + 1 ) + iteration;
				__uranite_push_frame( fileNames[(size_t)workerIndex].c_str(), markerLine, 1, functionNames[(size_t)workerIndex].c_str() );
				__uranite_push_frame( fileNames[(size_t)workerIndex].c_str(), markerLine + 1, 2, "innerWorker" );
				if( __uranite_get_frame_depth() != 2 ) {
					localFailures++;
				}
				UraniteStackFrame* top = __uranite_get_frame_at( 1 );
				if( top == nullptr || top->line != markerLine + 1 || strcmp( top->function, "innerWorker" ) != 0 ) {
					localFailures++;
				}
				__uranite_set_frame_location( markerLine + 1, 9 );
				top = __uranite_get_frame_at( 1 );
				if( top == nullptr || top->column != 9 ) {
					localFailures++;
				}
				UraniteStackFrame* bottom = __uranite_get_frame_at( 0 );
				if( bottom == nullptr || bottom->line != markerLine || bottom->function != functionNames[(size_t)workerIndex].c_str() ) {
					localFailures++;
				}
				__uranite_pop_frame();
				__uranite_pop_frame();
				if( __uranite_get_frame_depth() != 0 ) {
					localFailures++;
				}
			}
			failures[(size_t)workerIndex] = localFailures;
		} );
	}
	for( std::thread& thread : threads ) {
		thread.join();
	}
	for( int64_t workerIndex = 0; workerIndex < threadCount; workerIndex++ ) {
		EXPECT_EQ( failures[(size_t)workerIndex], 0 ) << "worker " << workerIndex;
	}
	EXPECT_EQ( __uranite_get_frame_depth(), 0 );
}

TEST_F( ExceptionTlsTest, FrameStackBoundsChecks ) {
	__uranite_pop_frame();
	EXPECT_EQ( __uranite_get_frame_depth(), 0 );
	EXPECT_EQ( __uranite_get_frame_at( 0 ), nullptr );
	EXPECT_EQ( __uranite_get_frame_at( -1 ), nullptr );
	for( int64_t index = 0; index < 5000; index++ ) {
		__uranite_push_frame( "bounds.urn", index, 1, "boundsFunction" );
	}
	EXPECT_EQ( __uranite_get_frame_depth(), 4096 );
	__uranite_restore_frames_to( -5 );
	EXPECT_EQ( __uranite_get_frame_depth(), 0 );
}

TEST_F( ExceptionTlsTest, ForeignPthreadStartsZeroInitialised ) {
	std::vector<ForeignWorkerContext> contexts( 4 );
	std::vector<pthread_t> threads( 4 );
	for( int64_t workerIndex = 0; workerIndex < 4; workerIndex++ ) {
		contexts[(size_t)workerIndex].workerIndex = workerIndex;
		contexts[(size_t)workerIndex].failures = -1;
		int createStatus = pthread_create( &threads[(size_t)workerIndex], nullptr, &ExceptionTlsTest::foreignWorkerMain, &contexts[(size_t)workerIndex] );
		ASSERT_EQ( createStatus, 0 );
	}
	for( int64_t workerIndex = 0; workerIndex < 4; workerIndex++ ) {
		int joinStatus = pthread_join( threads[(size_t)workerIndex], nullptr );
		EXPECT_EQ( joinStatus, 0 );
		EXPECT_EQ( contexts[(size_t)workerIndex].failures, 0 ) << "foreign worker " << workerIndex;
	}
}

TEST_F( ExceptionTlsTest, ConcurrentThrowUnwindFinallyCatchViaCompiledHelper ) {
	std::string helperSource = this->temporary + "/helper.urn";
	std::string helperObject = this->temporary + "/helper.o";
	std::string harnessSource = this->temporary + "/harness.c";
	std::string harnessBinary = this->temporary + "/harness";
	{
		std::ofstream file( helperSource );
		file << "package exception_tls_helper\n"
			<< "\n"
			<< "from uranite.errors.exception import Exception\n"
			<< "\n"
			<< "public function messageFor( I64 workerIndex ) -> String:\n"
			<< "    if workerIndex == 1:\n"
			<< "        return \"worker-error-1\"\n"
			<< "    elif workerIndex == 2:\n"
			<< "        return \"worker-error-2\"\n"
			<< "    elif workerIndex == 3:\n"
			<< "        return \"worker-error-3\"\n"
			<< "    elif workerIndex == 4:\n"
			<< "        return \"worker-error-4\"\n"
			<< "    elif workerIndex == 5:\n"
			<< "        return \"worker-error-5\"\n"
			<< "    elif workerIndex == 6:\n"
			<< "        return \"worker-error-6\"\n"
			<< "    elif workerIndex == 7:\n"
			<< "        return \"worker-error-7\"\n"
			<< "    return \"worker-error-0\"\n"
			<< "\n"
			<< "public function boomFor( String message ) -> Void:\n"
			<< "    raise new Exception( message )\n"
			<< "\n"
			<< "public function wrapperFor( String message ) -> Void:\n"
			<< "    String propagated = message\n"
			<< "    try:\n"
			<< "        boomFor( propagated )\n"
			<< "    finally:\n"
			<< "        propagated = propagated\n"
			<< "\n"
			<< "public function runWorker( I64 workerIndex, I64 iterations ) -> I64:\n"
			<< "    String expected = messageFor( workerIndex )\n"
			<< "    I64 rounds = iterations + 1\n"
			<< "    I64 finallyRuns = 0\n"
			<< "    I64 caughtRuns = 0\n"
			<< "    I64 mismatches = 0\n"
			<< "    for I64 iteration in 0...iterations:\n"
			<< "        try:\n"
			<< "            try:\n"
			<< "                wrapperFor( expected )\n"
			<< "            finally:\n"
			<< "                finallyRuns = finallyRuns + 1\n"
			<< "        except Exception as caught:\n"
			<< "            caughtRuns = caughtRuns + 1\n"
			<< "            if caught.getMessage() == expected:\n"
			<< "                mismatches = mismatches\n"
			<< "            else:\n"
			<< "                mismatches = mismatches + 1\n"
			<< "    if mismatches != 0:\n"
			<< "        return -1\n"
			<< "    if caughtRuns != rounds:\n"
			<< "        return -2\n"
			<< "    if finallyRuns != rounds:\n"
			<< "        return -3\n"
			<< "    return rounds\n";
	}
	CommandResult compileResult = this->runCommand( fmt::format( "./build/uranite --emit-obj {} -o {} 2>&1", helperSource, helperObject ) );
	ASSERT_EQ( compileResult.status, 0 ) << compileResult.output;
	CommandResult symbolsResult = this->runCommand( fmt::format( "nm {} 2>&1", helperObject ) );
	ASSERT_EQ( symbolsResult.status, 0 ) << symbolsResult.output;
	std::string workerSymbol;
	size_t symbolPosition = symbolsResult.output.find( ".runWorker" );
	ASSERT_NE( symbolPosition, std::string::npos ) << symbolsResult.output;
	size_t symbolStart = symbolsResult.output.rfind( ' ', symbolPosition );
	ASSERT_NE( symbolStart, std::string::npos );
	workerSymbol = symbolsResult.output.substr( symbolStart + 1, symbolPosition - symbolStart - 1 + strlen( ".runWorker" ) );
	{
		std::ofstream file( harnessSource );
		file << "#include <pthread.h>\n"
			<< "#include <stdint.h>\n"
			<< "#include <stdio.h>\n"
			<< "\n"
			<< "extern int64_t uraniteRunWorker( int64_t workerIndex, int64_t iterations ) __asm__( \"" << workerSymbol << "\" );\n"
			<< "\n"
			<< "static void* workerMain( void* argument ) {\n"
			<< "    int64_t workerIndex = (int64_t)(uintptr_t)argument;\n"
			<< "    int64_t result = uraniteRunWorker( workerIndex, 200 );\n"
			<< "    printf( \"worker %ld result %ld\\n\", (long)workerIndex, (long)result );\n"
			<< "    return (void*)(uintptr_t)result;\n"
			<< "}\n"
			<< "\n"
			<< "int main( void ) {\n"
			<< "    pthread_t threads[8];\n"
			<< "    for( int64_t index = 0; index < 8; index++ ) {\n"
			<< "        if( pthread_create( &threads[index], NULL, workerMain, (void*)(uintptr_t)index ) != 0 ) {\n"
			<< "            return 1;\n"
			<< "        }\n"
			<< "    }\n"
			<< "    int failures = 0;\n"
			<< "    for( int64_t index = 0; index < 8; index++ ) {\n"
			<< "        void* result = NULL;\n"
			<< "        pthread_join( threads[index], &result );\n"
			<< "        if( (int64_t)(uintptr_t)result != 201 ) {\n"
			<< "            failures++;\n"
			<< "        }\n"
			<< "    }\n"
			<< "    printf( \"failures %d\\n\", failures );\n"
			<< "    return failures == 0 ? 0 : 1;\n"
			<< "}\n";
	}
	CommandResult linkResult = this->runCommand( fmt::format( "gcc -no-pie -pthread {} {} build/runtime/liburanite-exception-runtime.a -o {} 2>&1", harnessSource, helperObject, harnessBinary ) );
	ASSERT_EQ( linkResult.status, 0 ) << linkResult.output;
	CommandResult runResult = this->runCommand( fmt::format( "{} 2>&1", harnessBinary ) );
	EXPECT_EQ( runResult.status, 0 ) << runResult.output;
	EXPECT_EQ( countOccurrences( runResult.output, "result 201" ), 8 ) << runResult.output;
	EXPECT_NE( runResult.output.find( "failures 0" ), std::string::npos ) << runResult.output;
}
