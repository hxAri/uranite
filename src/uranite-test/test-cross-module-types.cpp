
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
			std::unique_ptr<uranite::semantic::Analyzer> analyzer =
				std::make_unique<uranite::semantic::Analyzer>( this->diagnostic );
			analyzer->analyze( *program );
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
			result.status = WEXITSTATUS( rawStatus );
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
 * @brief User-facing regression: sibling nested same-name enums compile together.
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
}

/**
 * @test GenericInstantiationsAreNotMerged
 * @brief `Box<I64>` and `Box<Bool>` remain distinct monomorphized types and are never
 *        collapsed into the base generic declaration by declaration collection.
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
		"    Box<Bool> boolBox = new Box<Bool>( True )\n"
		"    if boolBox.item:\n"
		"        return intBox.item\n"
		"    return 0\n";

	std::unique_ptr<uranite::semantic::Analyzer> analyzer = this->analyzeSource( source, "generic.urn" );
	ASSERT_NE( analyzer, nullptr );

	uranite::semantic::TypeSharedPointer baseBox = analyzer->types().lookupType( "Box" );
	ASSERT_NE( baseBox, nullptr );
	EXPECT_EQ( baseBox->name, "Box" );
	EXPECT_EQ( baseBox->kind, uranite::semantic::Type::Kind::Class );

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
	ASSERT_GE( monomorphized.size(), 2u );
	EXPECT_NE( monomorphized[0].get(), monomorphized[1].get() );
	for( const uranite::semantic::TypeSharedPointer& mono : monomorphized ) {
		EXPECT_NE( mono.get(), baseBox.get() );
		std::shared_ptr<uranite::semantic::ClassType> monoClass =
			std::static_pointer_cast<uranite::semantic::ClassType>( mono );
		std::shared_ptr<uranite::semantic::ClassType> baseClass =
			std::static_pointer_cast<uranite::semantic::ClassType>( baseBox );
		EXPECT_EQ( monoClass->astDeclaration, baseClass->astDeclaration );
	}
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
