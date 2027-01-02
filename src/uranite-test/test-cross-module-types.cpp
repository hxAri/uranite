
//
// @author hxAri (hxari)
// @create 2026-12-31 00:00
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
#include <filesystem>
#include <fstream>
#include <fmt/format.h>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <sys/wait.h>
#include <unordered_set>
#include <vector>

#include "uranite/ast/node.hpp"
#include "uranite/compiler/driver.hpp"
#include "uranite/compiler/option.hpp"
#include "uranite/diagnostic/diagnostic.hpp"
#include "uranite/lexer/lexer.hpp"
#include "uranite/parser/parser.hpp"
#include "uranite/semantic/analyzer.hpp"
#include "uranite/semantic/typeref.hpp"

namespace {

	/**
	 * @brief Returns the variant names declared by an enum type.
	 *
	 * Parameters:
	 * - type: Registry type expected to be an EnumType.
	 *
	 * Returns:
	 * The ordered variant names, or an empty vector when the type is not an enum.
	 */
	std::vector<std::string> enumVariantNames( const uranite::semantic::TypeSharedPointer& type ) {
		std::vector<std::string> names;
		std::shared_ptr<uranite::semantic::EnumType> enumType =
			std::dynamic_pointer_cast<uranite::semantic::EnumType>( type );
		if( enumType == nullptr ) {
			return names;
		}
		for( const uranite::semantic::EnumVariantInfo& variant : enumType->variants ) {
			names.push_back( variant.name );
		}
		return names;
	}

	/**
	 * @brief Finds a named field on a class type.
	 *
	 * Parameters:
	 * - classType: Class type to inspect.
	 * - fieldName: Field name to locate.
	 *
	 * Returns:
	 * Pointer to the field info owned by the class, or nullptr when absent.
	 */
	const uranite::semantic::FieldInfo* findClassField(
		const std::shared_ptr<uranite::semantic::ClassType>& classType,
		const std::string& fieldName
	) {
		if( classType == nullptr ) {
			return nullptr;
		}
		for( const uranite::semantic::FieldInfo& field : classType->fields ) {
			if( field.name == fieldName ) {
				return &field;
			}
		}
		return nullptr;
	}

	/**
	 * @brief Reports whether a class declares a method with the given name.
	 *
	 * Parameters:
	 * - classType: Class type to inspect.
	 * - methodName: Method name to locate.
	 *
	 * Returns:
	 * True when a matching method exists.
	 */
	bool classDeclaresMethod(
		const std::shared_ptr<uranite::semantic::ClassType>& classType,
		const std::string& methodName
	) {
		if( classType == nullptr ) {
			return false;
		}
		for( const uranite::semantic::MethodInfo& method : classType->methods ) {
			if( method.name == methodName ) {
				return true;
			}
		}
		return false;
	}

	/**
	 * @brief Looks up an accumulated type without throwing on missing keys.
	 *
	 * Parameters:
	 * - types: Accumulated module type map.
	 * - qualifiedName: Registry key to fetch.
	 *
	 * Returns:
	 * The registered type, or nullptr when the key is absent.
	 */
	uranite::semantic::TypeSharedPointer lookupAccumulatedType(
		const std::unordered_map<std::string, uranite::semantic::TypeSharedPointer>& types,
		const std::string& qualifiedName
	) {
		std::unordered_map<std::string, uranite::semantic::TypeSharedPointer>::const_iterator iterator =
			types.find( qualifiedName );
		if( iterator == types.end() ) {
			return nullptr;
		}
		return iterator->second;
	}

	/**
	 * @brief Collects the distinct enum types registered under a bare short name.
	 *
	 * Parameters:
	 * - analyzer: Analyzer whose registry is scanned.
	 * - shortName: Bare enum name to match.
	 *
	 * Returns:
	 * Distinct enum type instances carrying the requested short name.
	 */
	std::vector<std::shared_ptr<uranite::semantic::EnumType>> collectEnumsByShortName(
		const uranite::semantic::Analyzer& analyzer,
		const std::string& shortName
	) {
		std::vector<std::shared_ptr<uranite::semantic::EnumType>> result;
		std::unordered_set<uranite::semantic::Type*> seen;
		for( const auto& entry : analyzer.types().getUserTypes() ) {
			const uranite::semantic::TypeSharedPointer& candidate = entry.second;
			if( candidate == nullptr || candidate->name != shortName ||
				candidate->kind != uranite::semantic::Type::Kind::Enum ) {
				continue;
			}
			std::shared_ptr<uranite::semantic::EnumType> enumType =
				std::static_pointer_cast<uranite::semantic::EnumType>( candidate );
			if( seen.insert( enumType.get() ).second ) {
				result.push_back( enumType );
			}
		}
		return result;
	}

} // namespace

/**
 * @class CrossModuleTypesTest
 * @brief Focused regression tests for cross-module type identity, nested same-name
 *        declarations, generic instantiation isolation, and declaration lookup safety.
 */
class CrossModuleTypesTest : public ::testing::Test {

	protected:

		/** @brief Result of compiling and optionally running a temporary source file. */
		struct CommandResult {
			std::string output;
			int status;
		};

		/** @brief Compiler binary used by end-to-end checks. */
		std::string compiler = "./build/uranite";

		/** @brief Scratch directory for generated modules and binaries. */
		std::string temporary = "/tmp/uranite-test-cross-module-types";

		/** @brief Shared diagnostic engine for in-process parsing and analysis. */
		uranite::diagnostic::Engine diagnostic { 200, 200 };

		void SetUp() override {
			this->diagnostic.setConsolPrintable( false );
			std::error_code errorCode;
			std::filesystem::remove_all( this->temporary, errorCode );
			std::filesystem::create_directories( this->temporary, errorCode );
		}

		void TearDown() override {
			std::error_code errorCode;
			std::filesystem::remove_all( this->temporary, errorCode );
		}

		/**
		 * @brief Parses Uranite source into an AST program.
		 *
		 * Parameters:
		 * - code: Source text.
		 * - filename: Source filename attached to tokens.
		 *
		 * Returns:
		 * Parsed program, or nullptr on parse failure.
		 */
		uranite::ast::nodes::ProgramSharedPointer parseProgram( const std::string& code, const std::string& filename = "test.urn" ) {
			this->diagnostic.setConsolPrintable( false );
			uranite::lexer::Lexer lexer( code, filename, this->diagnostic );
			uranite::parser::Parser parser( lexer.tokenize(), this->diagnostic );
			return parser.parse();
		}

		/**
		 * @brief Parses and fully analyzes one source file.
		 *
		 * Parameters:
		 * - code: Source text.
		 * - filename: Source filename attached to tokens.
		 *
		 * Returns:
		 * The analyzer used, so callers can inspect its registry.
		 */
		std::unique_ptr<uranite::semantic::Analyzer> analyzeSource( const std::string& code, const std::string& filename = "test.urn" ) {
			uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( code, filename );
			if( program == nullptr ) {
				return nullptr;
			}
			std::unique_ptr<uranite::semantic::Analyzer> analyzer = std::make_unique<uranite::semantic::Analyzer>( this->diagnostic );
			bool analysisSucceeded = analyzer->analyze( *program );
			if( analysisSucceeded == false ) {
				return nullptr;
			}
			return analyzer;
		}

		/**
		 * @brief Writes a source file into the scratch directory.
		 *
		 * Parameters:
		 * - name: File name relative to the scratch directory.
		 * - code: Source text.
		 *
		 * Returns:
		 * Absolute path of the written file.
		 */
		std::string writeSource( const std::string& name, const std::string& code ) {
			std::string path = this->temporary + "/" + name;
			std::ofstream file( path );
			file << code;
			file.close();
			return path;
		}

		/**
		 * @brief Runs a shell command and captures combined output and exit status.
		 *
		 * Parameters:
		 * - command: Command line executed through the shell.
		 *
		 * Returns:
		 * Captured stdout/stderr and the process exit status.
		 */
		CommandResult runCommand( const std::string& command ) {
			CommandResult result { "", 1 };
			FILE* pipe = popen( command.c_str(), "r" );
			if( pipe == nullptr ) {
				return result;
			}
			char buffer[256];
			while( fgets( buffer, sizeof( buffer ), pipe ) != nullptr ) {
				result.output += buffer;
			}
			int rawStatus = pclose( pipe );
			// A signal death (SIGSEGV/SIGABRT) must never be reported through WEXITSTATUS,
			// which can read as 0 and turn a compiler crash into a false-green test.
			if( rawStatus == -1 ) {
				result.status = -1;
			}
			else if( WIFEXITED( rawStatus ) == false ) {
				result.status = 128 + WTERMSIG( rawStatus );
			}
			else {
				result.status = WEXITSTATUS( rawStatus );
			}
			return result;
		}

		/**
		 * @brief Compiles a scratch source file to a scratch binary.
		 *
		 * Parameters:
		 * - sourceName: Source file name relative to the scratch directory.
		 *
		 * Returns:
		 * Compiler output and status.
		 */
		CommandResult compile( const std::string& sourceName ) {
			std::string sourcePath = this->temporary + "/" + sourceName;
			std::string binaryPath = this->temporary + "/out-" + sourceName + ".bin";
			std::string command = fmt::format( "{} {} -o {} --max-errors 20 2>&1", this->compiler, sourcePath, binaryPath );
			return this->runCommand( command );
		}

};

/**
 * @test SameFileNestedSameNameEnumsRemainDistinct
 * @brief Two sibling classes each declaring a nested `State` enum keep distinct
 *        qualified identities, variants, and registry objects.
 */
TEST_F( CrossModuleTypesTest, SameFileNestedSameNameEnumsRemainDistinct ) {
	const std::string source =
		"package nestedtest\n"
		"\n"
		"public class A:\n"
		"    public enum State:\n"
		"        unit Ready\n"
		"        unit Busy\n"
		"    public State state\n"
		"    public function A( self ) -> Void:\n"
		"        self.state = State.Ready\n"
		"    public function code( self ) -> I64:\n"
		"        if self.state == State.Ready:\n"
		"            return 1\n"
		"        return 2\n"
		"\n"
		"public class B:\n"
		"    public enum State:\n"
		"        unit Open\n"
		"        unit Closed\n"
		"    public State state\n"
		"    public function B( self ) -> Void:\n"
		"        self.state = State.Open\n"
		"    public function code( self ) -> I64:\n"
		"        if self.state == State.Open:\n"
		"            return 3\n"
		"        return 4\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "nested.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	EXPECT_TRUE( analyzer.analyze( *program ) );

	std::shared_ptr<uranite::semantic::EnumType> stateA =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( analyzer.types().lookupType( "nestedtest.A.State" ) );
	std::shared_ptr<uranite::semantic::EnumType> stateB =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( analyzer.types().lookupType( "nestedtest.B.State" ) );
	ASSERT_NE( stateA, nullptr );
	ASSERT_NE( stateB, nullptr );
	EXPECT_NE( stateA.get(), stateB.get() );
	EXPECT_EQ( stateA->qualified, "nestedtest.A.State" );
	EXPECT_EQ( stateB->qualified, "nestedtest.B.State" );

	std::vector<std::string> variantsA = enumVariantNames( stateA );
	std::vector<std::string> variantsB = enumVariantNames( stateB );
	EXPECT_EQ( variantsA, ( std::vector<std::string>{ "Ready", "Busy" } ) );
	EXPECT_EQ( variantsB, ( std::vector<std::string>{ "Open", "Closed" } ) );

	std::vector<std::shared_ptr<uranite::semantic::EnumType>> allStateEnums = collectEnumsByShortName( analyzer, "State" );
	EXPECT_EQ( allStateEnums.size(), 2u );

	// Nested types must not occupy the global bare short-name slot.
	uranite::semantic::TypeSharedPointer bareState = analyzer.types().lookupType( "State" );
	if( bareState != nullptr ) {
		EXPECT_NE( bareState->qualified, "nestedtest.A.State" );
		EXPECT_NE( bareState->qualified, "nestedtest.B.State" );
	}
}

/**
 * @test NestedSameNameEnumsCompileEndToEnd
 * @brief Sibling nested same-name enums compile and their `.name` metadata resolves to the
 *        declaring nested enum (qualified lookup), emitting each variant name into the binary.
 */
TEST_F( CrossModuleTypesTest, NestedSameNameEnumsCompileEndToEnd ) {
	this->writeSource( "nested-e2e.urn",
		"package nestedprobe\n"
		"from uranite.io.console import putsln\n"
		"\n"
		"public class A:\n"
		"    public enum State:\n"
		"        unit Ready\n"
		"        unit Busy\n"
		"    public State state\n"
		"    public function A( self ) -> Void:\n"
		"        self.state = State.Ready\n"
		"    public function report( self ) -> Void:\n"
		"        putsln( self.state.name )\n"
		"\n"
		"public class B:\n"
		"    public enum State:\n"
		"        unit Open\n"
		"        unit Closed\n"
		"    public State state\n"
		"    public function B( self ) -> Void:\n"
		"        self.state = State.Open\n"
		"    public function report( self ) -> Void:\n"
		"        putsln( self.state.name )\n"
		"\n"
		"public function main() -> I32:\n"
		"    A a = new A()\n"
		"    B b = new B()\n"
		"    a.report()\n"
		"    b.report()\n"
		"    return 0\n"
	);
	CommandResult compiled = this->compile( "nested-e2e.urn" );
	EXPECT_EQ( compiled.status, 0 ) << compiled.output;

	// A binary that compiles but crashes or prints the wrong/empty variant names is still a
	// failure: execute it and assert both sibling nested enums report their own variant name
	// through the direct `.name` metadata path (no equality-branch workaround).
	const std::string binaryPath = this->temporary + "/out-nested-e2e.urn.bin";
	CommandResult executed = this->runCommand( binaryPath + " 2>&1" );
	EXPECT_EQ( executed.status, 0 ) << "binary output:\n" << executed.output;
	EXPECT_NE( executed.output.find( "Ready" ), std::string::npos )
		<< "expected A.State.Ready in output:\n" << executed.output;
	EXPECT_NE( executed.output.find( "Open" ), std::string::npos )
		<< "expected B.State.Open in output:\n" << executed.output;
	EXPECT_EQ( executed.output.find( "Busy" ), std::string::npos )
		<< "constructor selected Ready, not Busy:\n" << executed.output;
	EXPECT_EQ( executed.output.find( "Closed" ), std::string::npos )
		<< "constructor selected Open, not Closed:\n" << executed.output;
}

/**
 * @test GenericInstantiationsAreNotMerged
 * @brief `Box<I64>` and `Box<Boolean>` remain distinct monomorphized types and are never
 *        collapsed into the base generic declaration by declaration collection.
 *
 * The bare unit-test registry names the core primitives with their internal spelling
 * (`IntegerType(64, true)` -> `i64`, the bool singleton -> `bool`); production loads the
 * stdlib `I64`/`Boolean` wrapper classes and renders the source spelling. The expected mono
 * names are therefore derived from the registry-resolved argument type names instead of
 * hardcoding one layer's spelling. `Bool` is intentionally NOT used: it is not a Uranite type
 * and is covered by `BoolTypeNameIsNotARegisteredType`.
 */
TEST_F( CrossModuleTypesTest, GenericInstantiationsAreNotMerged ) {
	const std::string source =
		"package genprobe\n"
		"\n"
		"public class Box<T>:\n"
		"    public T item\n"
		"    public function Box( self, T item ) -> Void:\n"
		"        self.item = item\n"
		"\n"
		"public function useBoxes() -> I64:\n"
		"    Box<I64> intBox = new Box<I64>( 42 )\n"
		"    Box<Boolean> booleanBox = new Box<Boolean>( True )\n"
		"    if booleanBox.item:\n"
		"        return intBox.item\n"
		"    return 0\n";

	std::unique_ptr<uranite::semantic::Analyzer> analyzer = this->analyzeSource( source, "generic.urn" );
	ASSERT_NE( analyzer, nullptr );

	uranite::semantic::TypeSharedPointer baseBox = analyzer->types().lookupType( "Box" );
	ASSERT_NE( baseBox, nullptr );
	EXPECT_EQ( baseBox->name, "Box" );
	EXPECT_EQ( baseBox->kind, uranite::semantic::Type::Kind::Class );

	// Resolve the same primitive identities the monomorphizer uses so the expected strings are
	// exact regardless of whether a registry stores the source or internal primitive spelling.
	uranite::semantic::TypeSharedPointer i64Argument = analyzer->types().lookupType( "I64" );
	uranite::semantic::TypeSharedPointer booleanArgument = analyzer->types().lookupType( "Boolean" );
	ASSERT_NE( i64Argument, nullptr );
	ASSERT_NE( booleanArgument, nullptr );
	const std::string expectedIntegerMonomorphName = "Box<" + i64Argument->name + ">";
	const std::string expectedBooleanMonomorphName = "Box<" + booleanArgument->name + ">";

	std::vector<uranite::semantic::TypeSharedPointer> monomorphized;
	std::unordered_set<uranite::semantic::Type*> seen;
	for( const auto& entry : analyzer->types().getUserTypes() ) {
		const uranite::semantic::TypeSharedPointer& candidate = entry.second;
		if( candidate == nullptr || candidate->kind != uranite::semantic::Type::Kind::Class ) {
			continue;
		}
		if( candidate->name.rfind( "Box<", 0 ) != 0 ) {
			continue;
		}
		if( seen.insert( candidate.get() ).second ) {
			monomorphized.push_back( candidate );
		}
	}
	ASSERT_EQ( monomorphized.size(), 2u );
	EXPECT_NE( monomorphized[0].get(), monomorphized[1].get() );
	std::unordered_set<std::string> monomorphizedNames;
	for( const uranite::semantic::TypeSharedPointer& mono : monomorphized ) {
		ASSERT_NE( mono, nullptr );
		monomorphizedNames.insert( mono->name );
		EXPECT_NE( mono.get(), baseBox.get() );
		std::shared_ptr<uranite::semantic::ClassType> monoClass =
			std::static_pointer_cast<uranite::semantic::ClassType>( mono );
		std::shared_ptr<uranite::semantic::ClassType> baseClass =
			std::static_pointer_cast<uranite::semantic::ClassType>( baseBox );
		EXPECT_EQ( monoClass->astDeclaration, baseClass->astDeclaration );
	}
	// Exact monomorphized identities: the two type arguments must not be collapsed or renamed.
	EXPECT_EQ( monomorphizedNames.size(), 2u );
	EXPECT_TRUE( monomorphizedNames.count( expectedIntegerMonomorphName ) == 1 )
		<< "missing " << expectedIntegerMonomorphName << "; names: " << ::testing::PrintToString( monomorphizedNames );
	EXPECT_TRUE( monomorphizedNames.count( expectedBooleanMonomorphName ) == 1 )
		<< "missing " << expectedBooleanMonomorphName << "; names: " << ::testing::PrintToString( monomorphizedNames );
}

/**
 * @test BoolTypeNameIsNotARegisteredType
 * @brief `Bool` is deliberately not a Uranite type name. The boolean type is `Boolean`
 *        (stdlib wrapper) / the `bool` primitive, so typo/spelling `Bool` must produce an
 *        unknown-type diagnostic and must never be silently aliased by tests or the compiler.
 */
TEST_F( CrossModuleTypesTest, BoolTypeNameIsNotARegisteredType ) {
	const std::string source =
		"package typoguard\n"
		"\n"
		"public class Holder:\n"
		"    public Bool flag\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "bool-typo.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );

	// No bare-registry primitive alias exists for `Bool` before or after analysis.
	EXPECT_EQ( analyzer.types().lookupType( "Bool" ), nullptr );
	EXPECT_FALSE( analyzer.analyze( *program ) );
	EXPECT_EQ( analyzer.types().lookupType( "Bool" ), nullptr );

	bool hasUnknownBoolDiagnostic = false;
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.messages.find( "unknown type" ) != std::string::npos &&
			diagnosticEntry.messages.find( "\"Bool\"" ) != std::string::npos ) {
			hasUnknownBoolDiagnostic = true;
		}
	}
	EXPECT_TRUE( hasUnknownBoolDiagnostic )
		<< "expected an `unknown type \"Bool\"` diagnostic for the unsupported Bool spelling";
}

/**
 * @test ForeignSyntheticDeclarationIsNotAdopted
 * @brief A declaration-less placeholder from another package is never returned for a
 *        local same-named declaration with a different qualified identity.
 */
TEST_F( CrossModuleTypesTest, ForeignSyntheticDeclarationIsNotAdopted ) {
	const std::string source =
		"package localpkg\n"
		"public enum TaskState:\n"
		"    unit LocalA\n"
		"    unit LocalB\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "local.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );

	std::shared_ptr<uranite::semantic::EnumType> foreign =
		std::make_shared<uranite::semantic::EnumType>( "TaskState" );
	foreign->package = "foreignpkg";
	foreign->qualified = "foreignpkg.TaskState";
	analyzer.types().registerType( "foreignpkg.TaskState", foreign );
	analyzer.types().registerType( "TaskState", foreign );

	EXPECT_TRUE( analyzer.analyzeModuleRegistration( *program ) );

	std::shared_ptr<uranite::semantic::EnumType> localEnum =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( analyzer.types().lookupType( "localpkg.TaskState" ) );
	ASSERT_NE( localEnum, nullptr );
	EXPECT_NE( localEnum.get(), foreign.get() );
	EXPECT_NE( localEnum->astDeclaration, nullptr );
	EXPECT_EQ( enumVariantNames( localEnum ), ( std::vector<std::string>{ "LocalA", "LocalB" } ) );

	uranite::semantic::TypeSharedPointer foreignLookup = analyzer.types().lookupType( "foreignpkg.TaskState" );
	EXPECT_EQ( foreignLookup.get(), foreign.get() );

	uranite::semantic::TypeSharedPointer shortSlot = analyzer.types().lookupType( "TaskState" );
	ASSERT_NE( shortSlot, nullptr );
	EXPECT_EQ( shortSlot->qualified, "localpkg.TaskState" );
}

/**
 * @test MatchingQualifiedSyntheticDeclarationIsAdopted
 * @brief A declaration-less placeholder with the exact same qualified identity is
 *        preserved and populated instead of being replaced by a fresh object.
 */
TEST_F( CrossModuleTypesTest, MatchingQualifiedSyntheticDeclarationIsAdopted ) {
	const std::string source =
		"package adoptpkg\n"
		"public enum TaskState:\n"
		"    unit Pending\n"
		"    unit Done\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "adopt.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );

	std::shared_ptr<uranite::semantic::EnumType> synthetic =
		std::make_shared<uranite::semantic::EnumType>( "TaskState" );
	synthetic->package = "adoptpkg";
	synthetic->qualified = "adoptpkg.TaskState";
	analyzer.types().registerType( "adoptpkg.TaskState", synthetic );
	analyzer.types().registerType( "TaskState", synthetic );

	EXPECT_TRUE( analyzer.analyzeModuleRegistration( *program ) );

	uranite::semantic::TypeSharedPointer adopted = analyzer.types().lookupType( "adoptpkg.TaskState" );
	ASSERT_NE( adopted, nullptr );
	EXPECT_EQ( adopted.get(), synthetic.get() );
	std::shared_ptr<uranite::semantic::EnumType> adoptedEnum =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( adopted );
	ASSERT_NE( adoptedEnum, nullptr );
	EXPECT_NE( adoptedEnum->astDeclaration, nullptr );
	EXPECT_EQ( enumVariantNames( adoptedEnum ), ( std::vector<std::string>{ "Pending", "Done" } ) );
}

/**
 * @test DriverCrossModuleSameNameTypesStayIsolated
 * @brief Two modules declaring same-named `Task` classes and `TaskState` enums keep
 *        distinct qualified identities, fields, variants, and methods when loaded together.
 */
TEST_F( CrossModuleTypesTest, DriverCrossModuleSameNameTypesStayIsolated ) {
	this->writeSource( "xa_task.urn",
		"package taska\n"
		"public enum TaskState backed I64:\n"
		"    unit Idle 10\n"
		"    unit Running 20\n"
		"    unit Done 30\n"
		"public class Task:\n"
		"    public TaskState state\n"
		"    public I64 identifier\n"
		"    public function Task( self, I64 identifier ) -> Void:\n"
		"        self.identifier = identifier\n"
		"        self.state = TaskState.Idle\n"
		"    public function start( self ) -> Void:\n"
		"        self.state = TaskState.Running\n"
		"    public function finish( self ) -> Void:\n"
		"        self.state = TaskState.Done\n"
	);
	this->writeSource( "xb_task.urn",
		"package taskb\n"
		"public enum TaskState backed I64:\n"
		"    unit Open 40\n"
		"    unit Closed 50\n"
		"public class Task:\n"
		"    public TaskState state\n"
		"    public I64 serial\n"
		"    public function Task( self, I64 serial ) -> Void:\n"
		"        self.serial = serial\n"
		"        self.state = TaskState.Open\n"
		"    public function close( self ) -> Void:\n"
		"        self.state = TaskState.Closed\n"
	);

	uranite::compiler::Options options;
	options.output.source = this->temporary + "/main.urn";
	options.maximumErrorCount = 200;
	uranite::compiler::Driver driver( options );
	uranite::ast::nodes::ProgramSharedPointer target = this->parseProgram( "package driverprobe\n", "main.urn" );
	ASSERT_NE( target, nullptr );

	EXPECT_TRUE( driver.loadModule( this->temporary + "/xa_task.urn", *target ) );
	EXPECT_TRUE( driver.loadModule( this->temporary + "/xb_task.urn", *target ) );

	const std::unordered_map<std::string, uranite::semantic::TypeSharedPointer>& types =
		driver.accumulatedModuleTypes();

	std::shared_ptr<uranite::semantic::EnumType> stateA =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( lookupAccumulatedType( types, "taska.TaskState" ) );
	std::shared_ptr<uranite::semantic::EnumType> stateB =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( lookupAccumulatedType( types, "taskb.TaskState" ) );
	std::shared_ptr<uranite::semantic::ClassType> taskA =
		std::dynamic_pointer_cast<uranite::semantic::ClassType>( lookupAccumulatedType( types, "taska.Task" ) );
	std::shared_ptr<uranite::semantic::ClassType> taskB =
		std::dynamic_pointer_cast<uranite::semantic::ClassType>( lookupAccumulatedType( types, "taskb.Task" ) );

	ASSERT_NE( stateA, nullptr );
	ASSERT_NE( stateB, nullptr );
	ASSERT_NE( taskA, nullptr );
	ASSERT_NE( taskB, nullptr );
	EXPECT_NE( stateA.get(), stateB.get() );
	EXPECT_NE( taskA.get(), taskB.get() );

	EXPECT_EQ( enumVariantNames( stateA ), ( std::vector<std::string>{ "Idle", "Running", "Done" } ) );
	EXPECT_EQ( enumVariantNames( stateB ), ( std::vector<std::string>{ "Open", "Closed" } ) );

	const uranite::semantic::FieldInfo* stateFieldA = findClassField( taskA, "state" );
	const uranite::semantic::FieldInfo* idFieldA = findClassField( taskA, "identifier" );
	const uranite::semantic::FieldInfo* stateFieldB = findClassField( taskB, "state" );
	const uranite::semantic::FieldInfo* serialFieldB = findClassField( taskB, "serial" );
	ASSERT_NE( stateFieldA, nullptr );
	ASSERT_NE( idFieldA, nullptr );
	ASSERT_NE( stateFieldB, nullptr );
	ASSERT_NE( serialFieldB, nullptr );

	ASSERT_NE( stateFieldA->type, nullptr );
	ASSERT_NE( stateFieldB->type, nullptr );
	EXPECT_EQ( stateFieldA->type->qualified, "taska.TaskState" );
	EXPECT_EQ( stateFieldB->type->qualified, "taskb.TaskState" );

	EXPECT_TRUE( classDeclaresMethod( taskA, "start" ) );
	EXPECT_TRUE( classDeclaresMethod( taskA, "finish" ) );
	EXPECT_TRUE( classDeclaresMethod( taskB, "close" ) );
	EXPECT_FALSE( classDeclaresMethod( taskA, "close" ) );
}

/**
 * @test DriverImportedFieldResolvesToOriginModule
 * @brief A module field typed by a selectively imported enum resolves to the origin
 *        module's type even when a third module's same-named enum owns the global slot.
 */
TEST_F( CrossModuleTypesTest, DriverImportedFieldResolvesToOriginModule ) {
	this->writeSource( "phasec.urn",
		"package phasec\n"
		"public enum Phase:\n"
		"    unit Alpha\n"
		"    unit Beta\n"
		"    unit Gamma\n"
	);
	this->writeSource( "phaseb.urn",
		"package phaseb\n"
		"public enum Phase:\n"
		"    unit Idle\n"
		"    unit Working\n"
	);
	this->writeSource( "holdera.urn",
		"package holdera\n"
		"from phaseb import Phase\n"
		"public class Holder:\n"
		"    public Phase phase\n"
		"    public I64 count\n"
		"    public function Holder( self ) -> Void:\n"
		"        self.count = 0\n"
	);

	uranite::compiler::Options options;
	options.output.source = this->temporary + "/main.urn";
	options.maximumErrorCount = 200;
	uranite::compiler::Driver driver( options );
	uranite::ast::nodes::ProgramSharedPointer target = this->parseProgram( "package driverprobe\n", "main.urn" );
	ASSERT_NE( target, nullptr );

	// Load the conflicting module first so its short-name entry occupies the global slot.
	EXPECT_TRUE( driver.loadModule( this->temporary + "/phasec.urn", *target ) );
	EXPECT_TRUE( driver.loadModule( this->temporary + "/phaseb.urn", *target ) );
	EXPECT_TRUE( driver.loadModule( this->temporary + "/holdera.urn", *target ) );

	const std::unordered_map<std::string, uranite::semantic::TypeSharedPointer>& types =
		driver.accumulatedModuleTypes();

	std::shared_ptr<uranite::semantic::EnumType> phaseB =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( lookupAccumulatedType( types, "phaseb.Phase" ) );
	std::shared_ptr<uranite::semantic::EnumType> phaseC =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( lookupAccumulatedType( types, "phasec.Phase" ) );
	std::shared_ptr<uranite::semantic::ClassType> holder =
		std::dynamic_pointer_cast<uranite::semantic::ClassType>( lookupAccumulatedType( types, "holdera.Holder" ) );
	ASSERT_NE( phaseB, nullptr );
	ASSERT_NE( phaseC, nullptr );
	ASSERT_NE( holder, nullptr );
	EXPECT_NE( phaseB.get(), phaseC.get() );

	const uranite::semantic::FieldInfo* phaseField = findClassField( holder, "phase" );
	ASSERT_NE( phaseField, nullptr );
	ASSERT_NE( phaseField->type, nullptr );
	EXPECT_EQ( phaseField->type->qualified, "phaseb.Phase" );
	EXPECT_EQ( phaseField->type.get(), phaseB.get() );
}

/**
 * @test ForeignBarePlaceholderDoesNotShadowLocalType
 * @brief A declaration-less foreign compound placeholder in the global bare slot must not be
 *        returned by resolveTypeName when the active file declares the same short name.
 */
TEST_F( CrossModuleTypesTest, ForeignBarePlaceholderDoesNotShadowLocalType ) {
	const std::string source =
		"package localpkg\n"
		"public enum TaskState:\n"
		"    unit LocalA\n"
		"    unit LocalB\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "local.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	EXPECT_TRUE( analyzer.analyzeModuleRegistration( *program ) );

	// Foreign forward/descriptor placeholder: no AST, non-empty foreign package, but a bare
	// (constructor-default) qualified name. This is the shape that used to take the fast path.
	std::shared_ptr<uranite::semantic::EnumType> foreign =
		std::make_shared<uranite::semantic::EnumType>( "TaskState" );
	foreign->package = "foreignpkg";
	foreign->qualified = "TaskState";
	analyzer.types().registerType( "TaskState", foreign );

	uranite::semantic::TypeSharedPointer resolved =
		analyzer.resolveTypeByNameInFile( "TaskState", "local.urn" );
	ASSERT_NE( resolved, nullptr );
	EXPECT_NE( resolved.get(), foreign.get() );
	EXPECT_EQ( resolved->qualified, "localpkg.TaskState" );
	EXPECT_EQ( enumVariantNames( resolved ), ( std::vector<std::string>{ "LocalA", "LocalB" } ) );
}

/**
 * @test ForeignBarePlaceholderIsNotAdoptedByLocalDeclaration
 * @brief A bare-qualified placeholder owned by another package is rejected by the qualified
 *        identity check and is never mutated into the local declaration's identity.
 */
TEST_F( CrossModuleTypesTest, ForeignBarePlaceholderIsNotAdoptedByLocalDeclaration ) {
	const std::string source =
		"package localpkg\n"
		"public enum TaskState:\n"
		"    unit LocalA\n"
		"    unit LocalB\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "local.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );

	std::shared_ptr<uranite::semantic::EnumType> foreign =
		std::make_shared<uranite::semantic::EnumType>( "TaskState" );
	foreign->package = "foreignpkg";
	foreign->qualified = "TaskState";
	analyzer.types().registerType( "TaskState", foreign );

	EXPECT_TRUE( analyzer.analyzeModuleRegistration( *program ) );

	std::shared_ptr<uranite::semantic::EnumType> localEnum =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( analyzer.types().lookupType( "localpkg.TaskState" ) );
	ASSERT_NE( localEnum, nullptr );
	EXPECT_NE( localEnum.get(), foreign.get() );
	EXPECT_NE( localEnum->astDeclaration, nullptr );
	EXPECT_EQ( enumVariantNames( localEnum ), ( std::vector<std::string>{ "LocalA", "LocalB" } ) );

	// The foreign placeholder keeps its own package/qualified identity instead of being adopted.
	EXPECT_EQ( foreign->package, "foreignpkg" );
	EXPECT_EQ( foreign->qualified, "TaskState" );
}

/**
 * @test TopLevelAndNestedStateStayIsolated
 * @brief A top-level `State` and a nested `Outer.State` keep distinct qualified identities and
 *        the bare global slot resolves to the top-level declaration outside the enclosing class.
 */
TEST_F( CrossModuleTypesTest, TopLevelAndNestedStateStayIsolated ) {
	const std::string source =
		"package iso\n"
		"public enum State:\n"
		"    unit Global\n"
		"public class Outer:\n"
		"    public enum State:\n"
		"        unit Inner\n"
		"    public State inner\n"
		"    public function Outer( self ) -> Void:\n"
		"        self.inner = State.Inner\n"
		"public function useGlobal() -> State:\n"
		"    return State.Global\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "iso.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	EXPECT_TRUE( analyzer.analyze( *program ) );

	std::shared_ptr<uranite::semantic::EnumType> globalState =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( analyzer.types().lookupType( "iso.State" ) );
	std::shared_ptr<uranite::semantic::EnumType> nestedState =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( analyzer.types().lookupType( "iso.Outer.State" ) );
	ASSERT_NE( globalState, nullptr );
	ASSERT_NE( nestedState, nullptr );
	EXPECT_NE( globalState.get(), nestedState.get() );
	EXPECT_EQ( enumVariantNames( globalState ), ( std::vector<std::string>{ "Global" } ) );
	EXPECT_EQ( enumVariantNames( nestedState ), ( std::vector<std::string>{ "Inner" } ) );

	// Outside Outer the bare name resolves to the top-level State, never the nested one.
	uranite::semantic::TypeSharedPointer bare = analyzer.resolveTypeByNameInFile( "State", "iso.urn" );
	ASSERT_NE( bare, nullptr );
	EXPECT_EQ( bare->qualified, "iso.State" );
}

/**
 * @test NestedStateOutsideOuterIsRejectedNotForeign
 * @brief A bare nested type name used outside its enclosing class is an undefined identifier even
 *        when an unrelated module's global same-named type occupies the registry slot.
 */
TEST_F( CrossModuleTypesTest, NestedStateOutsideOuterIsRejectedNotForeign ) {
	const std::string source =
		"package nestedguard\n"
		"public class Outer:\n"
		"    public enum State:\n"
		"        unit Ready\n"
		"    public State state\n"
		"    public function Outer( self ) -> Void:\n"
		"        self.state = State.Ready\n"
		"public function outside() -> I64:\n"
		"    State selected = State.Ready\n"
		"    return 0\n";

	uranite::ast::nodes::ProgramSharedPointer program = this->parseProgram( source, "nested-guard.urn" );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );

	// Unrelated module's global State in the bare slot (declaration-less placeholder shape).
	std::shared_ptr<uranite::semantic::EnumType> foreignGlobalState =
		std::make_shared<uranite::semantic::EnumType>( "State" );
	foreignGlobalState->package = "otherpkg";
	foreignGlobalState->qualified = "otherpkg.State";
	analyzer.types().registerType( "State", foreignGlobalState );

	// Mirror the driver's module-flat set: top-level names only; the nested `State` is absent.
	uranite::semantic::ModuleImportScope fileScope;
	fileScope.identifiers.insert( "Outer" );
	fileScope.identifiers.insert( "outside" );
	std::unordered_map<std::string, uranite::semantic::ModuleImportScope> scopes;
	scopes["nested-guard.urn"] = fileScope;
	analyzer.setModuleImportScopes( scopes );

	EXPECT_FALSE( analyzer.analyze( *program ) );
	bool hasUndefinedState = false;
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.messages.find( "State" ) != std::string::npos &&
			diagnosticEntry.messages.find( "undefined" ) != std::string::npos ) {
			hasUndefinedState = true;
		}
	}
	EXPECT_TRUE( hasUndefinedState ) << "expected an undefined-identifier diagnostic for bare State outside Outer";
}

/**
 * @test DependencyImportScopeResolvesViaCanonicalPath
 * @brief A dependency loaded through a symlinked modules path records distinct source and
 *        canonical spellings, and cross-module imported field types still resolve while the
 *        dependency registration scopes are keyed under both spellings.
 */
TEST_F( CrossModuleTypesTest, DependencyImportScopeResolvesViaCanonicalPath ) {
	const std::string modulesReal = this->temporary + "/canonmods";
	const std::string packageDirectory = modulesReal + "/canondep";
	std::filesystem::create_directories( packageDirectory );

	const std::string baseModulePath = packageDirectory + "/base.urn";
	const std::string middleModulePath = packageDirectory + "/mid.urn";
	{
		std::ofstream baseFile( baseModulePath );
		baseFile <<
			"package canondep.base\n"
			"public enum BaseState:\n"
			"    unit BaseReady\n";
	}
	{
		std::ofstream middleFile( middleModulePath );
		middleFile <<
			"package canondep.mid\n"
			"from canondep.base import BaseState\n"
			"public class MidHolder:\n"
			"    public BaseState state\n"
			"    public function MidHolder( self ) -> Void:\n"
			"        self.state = BaseState.BaseReady\n";
	}

	// Symlink alias that canonicalizes to the real modules directory, forcing sourceFile (the
	// symlink spelling) to differ from ModuleInfo.canonicalPath.
	const std::string modulesLink = this->temporary + "/canonlink";
	std::error_code linkErrorCode;
	std::filesystem::create_directory_symlink( modulesReal, modulesLink, linkErrorCode );
	ASSERT_FALSE( linkErrorCode ) << "could not create modules symlink: " << linkErrorCode.message();

	uranite::compiler::Options options;
	options.output.source = this->temporary + "/canon-main.urn";
	options.modulesPath = modulesLink;
	// Non-stdlib qualnames are resolved through the include-path search (not modulesPath), so
	// point it at the symlinked modules root to exercise the source/canonical spelling split.
	options.includePaths.push_back( modulesLink );
	options.maximumErrorCount = 200;
	uranite::compiler::Driver driver( options );
	uranite::ast::nodes::ProgramSharedPointer target = this->parseProgram( "package canonroot\n", "canon-main.urn" );
	ASSERT_NE( target, nullptr );

	const std::string linkedMiddlePath = modulesLink + "/canondep/mid.urn";
	EXPECT_TRUE( driver.loadModule( linkedMiddlePath, *target ) );

	bool sawDistinctCanonicalSpelling = false;
	for( const std::pair<const std::string, uranite::compiler::ModuleInfo>& moduleEntry : driver.getModules() ) {
		const uranite::compiler::ModuleInfo& moduleInfo = moduleEntry.second;
		if( moduleInfo.canonicalPath.find( "canondep/base.urn" ) != std::string::npos &&
			moduleInfo.sourceFile.find( "canonlink" ) != std::string::npos &&
			moduleInfo.sourceFile != moduleInfo.canonicalPath ) {
			sawDistinctCanonicalSpelling = true;
		}
	}
	EXPECT_TRUE( sawDistinctCanonicalSpelling ) << "dependency should retain distinct symlink source and canonical paths";

	const std::unordered_map<std::string, uranite::semantic::TypeSharedPointer>& types =
		driver.accumulatedModuleTypes();
	std::shared_ptr<uranite::semantic::ClassType> middleHolder =
		std::dynamic_pointer_cast<uranite::semantic::ClassType>( lookupAccumulatedType( types, "canondep.mid.MidHolder" ) );
	ASSERT_NE( middleHolder, nullptr );
	const uranite::semantic::FieldInfo* stateField = findClassField( middleHolder, "state" );
	ASSERT_NE( stateField, nullptr );
	ASSERT_NE( stateField->type, nullptr );
	EXPECT_EQ( stateField->type->qualified, "canondep.base.BaseState" );
}

/**
 * @test BoolTypeNameCompilationRejectedEndToEnd
 * @brief The unsupported `Bool` spelling is rejected by the real compiler pipeline, not only by
 *        the analyzer unit path, so no codegen or builtin alias silently accepts it.
 */
TEST_F( CrossModuleTypesTest, BoolTypeNameCompilationRejectedEndToEnd ) {
	this->writeSource( "bool-e2e.urn",
		"package booltypoguard\n"
		"\n"
		"public class Holder:\n"
		"    public Bool flag\n"
	);
	CommandResult compiled = this->compile( "bool-e2e.urn" );
	EXPECT_NE( compiled.status, 0 ) << "Bool must not compile as a type:\n" << compiled.output;
	EXPECT_NE( compiled.output.find( "unknown type" ), std::string::npos ) << compiled.output;
	EXPECT_NE( compiled.output.find( "\"Bool\"" ), std::string::npos ) << compiled.output;
}

/**
 * @test CrossPackageSameNameClassMethodsEmitDistinctSymbolsEndToEnd
 * @brief Two packages declaring same-named `Task` classes with `start` methods keep distinct
 *        canonical LLVM symbols and execute their own implementations through aliased imports.
 */
TEST_F( CrossModuleTypesTest, CrossPackageSameNameClassMethodsEmitDistinctSymbolsEndToEnd ) {
	const std::string moduleRoot = this->temporary + "/taskmods";
	std::filesystem::create_directories( moduleRoot + "/taska" );
	std::filesystem::create_directories( moduleRoot + "/taskb" );
	this->writeSource( "taskmods/taska/task.urn",
		"package taska\n"
		"\n"
		"public class Task:\n"
		"    public function Task( self ) -> Void:\n"
		"        return\n"
		"    public function start( self ) -> String:\n"
		"        return \"taska-start\"\n"
	);
	this->writeSource( "taskmods/taskb/task.urn",
		"package taskb\n"
		"\n"
		"public class Task:\n"
		"    public function Task( self ) -> Void:\n"
		"        return\n"
		"    public function start( self ) -> String:\n"
		"        return \"taskb-start\"\n"
	);
	this->writeSource( "task-main.urn",
		"package taskcollision\n"
		"\n"
		"from uranite.io.console import putsln\n"
		"from taska.task import Task as TaskA\n"
		"from taskb.task import Task as TaskB\n"
		"\n"
		"public function main() -> I32:\n"
		"    TaskA first = new TaskA()\n"
		"    TaskB second = new TaskB()\n"
		"    putsln( first.start() )\n"
		"    putsln( second.start() )\n"
		"    return 0\n"
	);

	const std::string sourcePath = this->temporary + "/task-main.urn";
	const std::string binaryPath = this->temporary + "/task-collision.bin";
	const std::string compileCommand = fmt::format(
		"{} -O fast -I {} {} -o {} 2>&1", this->compiler, moduleRoot, sourcePath, binaryPath
	);
	CommandResult compiled = this->runCommand( compileCommand );
	EXPECT_EQ( compiled.status, 0 ) << compiled.output;

	CommandResult executed = this->runCommand( binaryPath + " 2>&1" );
	EXPECT_EQ( executed.status, 0 ) << "binary output:\n" << executed.output;
	EXPECT_NE( executed.output.find( "taska-start" ), std::string::npos ) << executed.output;
	EXPECT_NE( executed.output.find( "taskb-start" ), std::string::npos ) << executed.output;

	const std::string irPath = this->temporary + "/task-collision.ll";
	const std::string emitCommand = fmt::format(
		"{} --emit-llvm -I {} {} -o {} 2>&1", this->compiler, moduleRoot, sourcePath, irPath
	);
	CommandResult emitted = this->runCommand( emitCommand );
	EXPECT_EQ( emitted.status, 0 ) << emitted.output;

	std::ifstream irFile( irPath );
	ASSERT_TRUE( irFile.is_open() ) << "expected emitted LLVM IR at " << irPath;
	std::string irLine;
	int taskaDefinitions = 0;
	int taskbDefinitions = 0;
	while( std::getline( irFile, irLine ) ) {
		if( irLine.find( "define" ) == std::string::npos ) {
			continue;
		}
		if( irLine.find( "@taska.Task.start" ) != std::string::npos ) {
			taskaDefinitions++;
		}
		if( irLine.find( "@taskb.Task.start" ) != std::string::npos ) {
			taskbDefinitions++;
		}
	}
	EXPECT_EQ( taskaDefinitions, 1 ) << "expected exactly one taska.Task.start definition";
	EXPECT_EQ( taskbDefinitions, 1 ) << "expected exactly one taskb.Task.start definition";
}

/**
 * @test CrossPackageNestedRelativeNamesRemainIsolated
 * @brief `pkg1.A.State` and `pkg2.A.State` keep distinct qualified identities and variants and
 *        resolve from their declaring files and import origins instead of the global relative
 *        `A.State` slot overwriting one package with the other.
 */
TEST_F( CrossModuleTypesTest, CrossPackageNestedRelativeNamesRemainIsolated ) {
	const std::string moduleRoot = this->temporary + "/nested-mods";
	const std::string pkg1File = moduleRoot + "/pkg1/a.urn";
	const std::string pkg2File = moduleRoot + "/pkg2/a.urn";
	const std::string pkg1Source =
		"package pkg1\n"
		"\n"
		"public class A:\n"
		"    public enum State:\n"
		"        unit Ready1\n"
		"        unit Busy1\n";
	const std::string pkg2Source =
		"package pkg2\n"
		"\n"
		"public class A:\n"
		"    public enum State:\n"
		"        unit Open2\n"
		"        unit Closed2\n";
	std::filesystem::create_directories( moduleRoot + "/pkg1" );
	std::filesystem::create_directories( moduleRoot + "/pkg2" );
	this->writeSource( "nested-mods/pkg1/a.urn", pkg1Source );
	this->writeSource( "nested-mods/pkg2/a.urn", pkg2Source );

	// Full per-module analysis populates the nested enum variants; the Driver's accumulated
	// stub registry only carries identity, so verify variants against each analyzed module.
	{
		uranite::ast::nodes::ProgramSharedPointer pkg1Program = this->parseProgram( pkg1Source, pkg1File );
		ASSERT_NE( pkg1Program, nullptr );
		uranite::semantic::Analyzer pkg1Analyzer( this->diagnostic );
		ASSERT_TRUE( pkg1Analyzer.analyze( *pkg1Program ) );
		std::shared_ptr<uranite::semantic::EnumType> statePkg1 =
			std::dynamic_pointer_cast<uranite::semantic::EnumType>(
				pkg1Analyzer.types().lookupType( "pkg1.A.State" )
			);
		ASSERT_NE( statePkg1, nullptr );
		EXPECT_EQ( enumVariantNames( statePkg1 ), ( std::vector<std::string>{ "Ready1", "Busy1" } ) );
	}
	{
		uranite::ast::nodes::ProgramSharedPointer pkg2Program = this->parseProgram( pkg2Source, pkg2File );
		ASSERT_NE( pkg2Program, nullptr );
		uranite::semantic::Analyzer pkg2Analyzer( this->diagnostic );
		ASSERT_TRUE( pkg2Analyzer.analyze( *pkg2Program ) );
		std::shared_ptr<uranite::semantic::EnumType> statePkg2 =
			std::dynamic_pointer_cast<uranite::semantic::EnumType>(
				pkg2Analyzer.types().lookupType( "pkg2.A.State" )
			);
		ASSERT_NE( statePkg2, nullptr );
		EXPECT_EQ( enumVariantNames( statePkg2 ), ( std::vector<std::string>{ "Open2", "Closed2" } ) );
	}

	uranite::compiler::Options options;
	options.output.source = this->temporary + "/nested-root.urn";
	options.includePaths.push_back( moduleRoot );
	options.maximumErrorCount = 200;
	uranite::compiler::Driver driver( options );
	uranite::ast::nodes::ProgramSharedPointer rootProgram =
		this->parseProgram( "package nestedroot\n", "nested-root.urn" );
	ASSERT_NE( rootProgram, nullptr );
	EXPECT_TRUE( driver.loadModule( pkg1File, *rootProgram ) );
	EXPECT_TRUE( driver.loadModule( pkg2File, *rootProgram ) );

	const std::unordered_map<std::string, uranite::semantic::TypeSharedPointer>& types =
		driver.accumulatedModuleTypes();
	std::shared_ptr<uranite::semantic::EnumType> statePkg1 =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( lookupAccumulatedType( types, "pkg1.A.State" ) );
	std::shared_ptr<uranite::semantic::EnumType> statePkg2 =
		std::dynamic_pointer_cast<uranite::semantic::EnumType>( lookupAccumulatedType( types, "pkg2.A.State" ) );
	ASSERT_NE( statePkg1, nullptr );
	ASSERT_NE( statePkg2, nullptr );
	EXPECT_NE( statePkg1.get(), statePkg2.get() );
	EXPECT_EQ( statePkg1->qualified, "pkg1.A.State" );
	EXPECT_EQ( statePkg2->qualified, "pkg2.A.State" );

	uranite::semantic::Analyzer scopedAnalyzer( this->diagnostic );
	scopedAnalyzer.importModuleTypes( types );

	uranite::semantic::TypeSharedPointer resolvedPkg1 =
		scopedAnalyzer.resolveTypeByNameInFile( "A.State", pkg1File );
	uranite::semantic::TypeSharedPointer resolvedPkg2 =
		scopedAnalyzer.resolveTypeByNameInFile( "A.State", pkg2File );
	ASSERT_NE( resolvedPkg1, nullptr );
	ASSERT_NE( resolvedPkg2, nullptr );
	EXPECT_EQ( resolvedPkg1->qualified, "pkg1.A.State" );
	EXPECT_EQ( resolvedPkg2->qualified, "pkg2.A.State" );

	const std::string importingRootFile = this->temporary + "/nested-importing-root.urn";
	uranite::semantic::ModuleImportScope importingScope;
	importingScope.origins["A"].insert( pkg2File );
	std::unordered_map<std::string, uranite::semantic::ModuleImportScope> scopes;
	scopes[importingRootFile] = importingScope;
	scopedAnalyzer.setModuleImportScopes( scopes );
	uranite::semantic::TypeSharedPointer importedResolution =
		scopedAnalyzer.resolveTypeByNameInFile( "A.State", importingRootFile );
	ASSERT_NE( importedResolution, nullptr );
	EXPECT_EQ( importedResolution->qualified, "pkg2.A.State" );
}

/**
 * @test ConcurrentLibraryFilesEmitLLVMAsRootModules
 * @brief The six concurrent library files that used to fail with a spurious
 *        "XError does not implement Throwable" when compiled as the root module now emit LLVM.
 */
TEST_F( CrossModuleTypesTest, ConcurrentLibraryFilesEmitLLVMAsRootModules ) {
	std::string stdlibDirectory = "stdlibs";
	if( std::filesystem::exists( stdlibDirectory + "/concurrent" ) == false ) {
		stdlibDirectory = "../stdlibs";
	}
	const std::vector<std::string> rootModules = {
		"concurrent/coroutine/channel.urn",
		"concurrent/coroutine/coroutine.urn",
		"concurrent/coroutine/future.urn",
		"concurrent/coroutine/scheduler.urn",
		"concurrent/coroutine/task.urn",
		"concurrent/fiber/fiber.urn"
	};
	for( size_t moduleIndex = 0; moduleIndex < rootModules.size(); moduleIndex++ ) {
		const std::string sourcePath = stdlibDirectory + "/" + rootModules[moduleIndex];
		const std::string irOutputPath = fmt::format( "{}/concurrent-root-{}.ll", this->temporary, moduleIndex );
		const std::string command = fmt::format(
			"{} --emit-llvm {} -o {} 2>&1", this->compiler, sourcePath, irOutputPath
		);
		CommandResult result = this->runCommand( command );
		EXPECT_EQ( result.status, 0 ) << rootModules[moduleIndex] << ":\n" << result.output;
		std::error_code fileErrorCode;
		EXPECT_TRUE( std::filesystem::exists( irOutputPath, fileErrorCode ) )
			<< "missing LLVM output for " << rootModules[moduleIndex];
	}
}
