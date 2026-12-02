
//
// @author hxAri (hxari)
// @create 2026-12-02 00:00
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

#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

#include "uranite/ast/node.hpp"
#include "uranite/diagnostic/diagnostic.hpp"
#include "uranite/ir/hir.hpp"
#include "uranite/ir/hir/lowering.hpp"
#include "uranite/lexer/lexer.hpp"
#include "uranite/lookup/source.hpp"
#include "uranite/parser/parser.hpp"
#include "uranite/semantic/analyzer.hpp"
#include "uranite/semantic/symbol.hpp"
#include "uranite/token/token.hpp"

/**
 * @class EntityMetadataTest
 * @brief Test fixture for builtin entity metadata field resolution.
 * * This fixture inherits from Google Test's ::testing::Test and drives the
 * Lexer -> Parser -> Semantic Analyzer pipeline directly to verify the
 * compile-time resolution of the builtin metadata fields `__name__`, `__package__`,
 * and `__qualified__` as well as the reserved-name and read-only enforcement.
 */
class EntityMetadataTest : public ::testing::Test {
	
	protected:
		
		uranite::diagnostic::Engine diagnostic { 100, 100 };
		
		uranite::ast::nodes::ProgramSharedPointer parse( const std::string& code ) {
			this->diagnostic.setConsolPrintable( false );
			uranite::lexer::Lexer lexer( code, "test.urn", this->diagnostic );
			std::vector<uranite::token::Token> tokens( lexer.tokenize() );
			uranite::parser::Parser parser( tokens, this->diagnostic );
			return parser.parse();
		}
		
		bool analyze( uranite::ast::nodes::ProgramSharedPointer program ) {
			this->diagnostic.setConsolPrintable( false );
			uranite::semantic::Analyzer analyzer( this->diagnostic );
			return analyzer.analyze( *program );
		}
		
		uranite::ast::nodes::ClassDeclaration* findClass( uranite::ast::nodes::ProgramSharedPointer program, const std::string& name ) {
			for( uranite::ast::nodes::DeclarationSharedPointer& declaration : program->declarations ) {
				if( declaration != nullptr && declaration->kind == uranite::ast::Node::Kind::ClassDeclaration ) {
					uranite::ast::nodes::ClassDeclaration* classDeclaration = static_cast<uranite::ast::nodes::ClassDeclaration*>( declaration.get() );
					if( classDeclaration->name == name ) {
						return classDeclaration;
					}
				}
			}
			return nullptr;
		}
		
		uranite::ast::nodes::FunctionDeclaration* findFunction( uranite::ast::nodes::ProgramSharedPointer program, const std::string& name ) {
			for( uranite::ast::nodes::DeclarationSharedPointer& declaration : program->declarations ) {
				if( declaration != nullptr && declaration->kind == uranite::ast::Node::Kind::FunctionDeclaration ) {
					uranite::ast::nodes::FunctionDeclaration* functionDeclaration = static_cast<uranite::ast::nodes::FunctionDeclaration*>( declaration.get() );
					if( functionDeclaration->name == name ) {
						return functionDeclaration;
					}
				}
			}
			return nullptr;
		}
		
		uranite::ast::nodes::FunctionDeclaration* findMethod( uranite::ast::nodes::ClassDeclaration* classDeclaration, const std::string& name ) {
			if( classDeclaration == nullptr ) {
				return nullptr;
			}
			for( uranite::ast::nodes::DeclarationSharedPointer& methodDeclaration : classDeclaration->methods ) {
				if( methodDeclaration != nullptr && methodDeclaration->kind == uranite::ast::Node::Kind::FunctionDeclaration ) {
					uranite::ast::nodes::FunctionDeclaration* functionDeclaration = static_cast<uranite::ast::nodes::FunctionDeclaration*>( methodDeclaration.get() );
					if( functionDeclaration->name == name ) {
						return functionDeclaration;
					}
				}
			}
			return nullptr;
		}
		
		uranite::ast::nodes::VariableStatement* findVariableInFunction( uranite::ast::nodes::FunctionDeclaration* functionDeclaration, const std::string& name ) {
			if( functionDeclaration == nullptr ) {
				return nullptr;
			}
			for( uranite::ast::nodes::StatementSharedPointer& statement : functionDeclaration->body ) {
				if( statement == nullptr || statement->kind != uranite::ast::Node::Kind::VariableStatement ) {
					continue;
				}
				uranite::ast::nodes::VariableStatement* variableStatement = static_cast<uranite::ast::nodes::VariableStatement*>( statement.get() );
				if( variableStatement->name == name ) {
					return variableStatement;
				}
			}
			return nullptr;
		}
		
		uranite::ast::nodes::ReturnStatement* findReturnStatementInFunction( uranite::ast::nodes::FunctionDeclaration* functionDeclaration ) {
			if( functionDeclaration == nullptr ) {
				return nullptr;
			}
			for( uranite::ast::nodes::StatementSharedPointer& statement : functionDeclaration->body ) {
				if( statement != nullptr && statement->kind == uranite::ast::Node::Kind::ReturnStatement ) {
					return static_cast<uranite::ast::nodes::ReturnStatement*>( statement.get() );
				}
			}
			return nullptr;
		}
};

TEST_F( EntityMetadataTest, MetadataFieldOnClassEntityYieldsNameString ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Point:\n"
		"    public I64 coordX\n"
		"    public function Point( self, I64 coordX ) -> Void:\n"
		"        self.coordX = coordX\n"
		"    public function describe( self ) -> String:\n"
		"        return self.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::ClassDeclaration* classDeclaration( this->findClass( program, "Point" ) );
	ASSERT_NE( classDeclaration, nullptr );
	uranite::ast::nodes::FunctionDeclaration* describeFunction( this->findMethod( classDeclaration, "describe" ) );
	ASSERT_NE( describeFunction, nullptr );
	uranite::ast::nodes::ReturnStatement* returnStatement( this->findReturnStatementInFunction( describeFunction ) );
	ASSERT_NE( returnStatement, nullptr );
	ASSERT_NE( returnStatement->value, nullptr );
	ASSERT_EQ( returnStatement->value->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& metadataAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *returnStatement->value );
	ASSERT_EQ( metadataAccess.member, "__name__" );
	ASSERT_FALSE( metadataAccess.builtinMetadataValue.has_value() );
	ASSERT_EQ( returnStatement->value->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, MetadataFieldOnTypeEntityYieldsTypeName ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Point:\n"
		"    public I64 coordX\n"
		"public function main() -> Void:\n"
		"    String n = Point.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::FunctionDeclaration* mainFunction( this->findFunction( program, "main" ) );
	ASSERT_NE( mainFunction, nullptr );
	uranite::ast::nodes::VariableStatement* nameVariable( this->findVariableInFunction( mainFunction, "n" ) );
	ASSERT_NE( nameVariable, nullptr );
	ASSERT_NE( nameVariable->initializer, nullptr );
	ASSERT_EQ( nameVariable->initializer->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& metadataAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *nameVariable->initializer );
	EXPECT_EQ( metadataAccess.member, "__name__" );
	ASSERT_TRUE( metadataAccess.builtinMetadataValue.has_value() );
	EXPECT_EQ( *metadataAccess.builtinMetadataValue, "Point" );
	ASSERT_EQ( nameVariable->initializer->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, MetadataFieldOnInstanceReceiverYieldsEntityName ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box:\n"
		"    public I64 value\n"
		"public function getBoxName( Box box ) -> String:\n"
		"    return box.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::FunctionDeclaration* getBoxNameFunction( this->findFunction( program, "getBoxName" ) );
	ASSERT_NE( getBoxNameFunction, nullptr );
	uranite::ast::nodes::ReturnStatement* returnStatement( this->findReturnStatementInFunction( getBoxNameFunction ) );
	ASSERT_NE( returnStatement, nullptr );
	ASSERT_NE( returnStatement->value, nullptr );
	ASSERT_EQ( returnStatement->value->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& metadataAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *returnStatement->value );
	EXPECT_EQ( metadataAccess.member, "__name__" );
	ASSERT_FALSE( metadataAccess.builtinMetadataValue.has_value() );
	ASSERT_EQ( returnStatement->value->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, MetadataFieldOnGenericInstantiationYieldsBaseDeclarationName ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box<I64>:\n"
		"    public I64 value\n"
		"public function main() -> Void:\n"
		"    String n = Box<I64>.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::FunctionDeclaration* mainFunction( this->findFunction( program, "main" ) );
	ASSERT_NE( mainFunction, nullptr );
	uranite::ast::nodes::VariableStatement* nameVariable( this->findVariableInFunction( mainFunction, "n" ) );
	ASSERT_NE( nameVariable, nullptr );
	ASSERT_NE( nameVariable->initializer, nullptr );
	ASSERT_EQ( nameVariable->initializer->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& metadataAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *nameVariable->initializer );
	EXPECT_EQ( metadataAccess.member, "__name__" );
	ASSERT_TRUE( metadataAccess.builtinMetadataValue.has_value() );
	EXPECT_EQ( *metadataAccess.builtinMetadataValue, "Box" );
	ASSERT_EQ( nameVariable->initializer->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, MetadataFieldOnCallResultReceiverYieldsEntityName ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box<I64>:\n"
		"    public I64 value\n"
		"    public function getSelf( self ) -> Box<I64>:\n"
		"        return self\n"
		"public function getBoxName( Box<I64> box ) -> String:\n"
		"    return box.getSelf().__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::FunctionDeclaration* getBoxNameFunction( this->findFunction( program, "getBoxName" ) );
	ASSERT_NE( getBoxNameFunction, nullptr );
	uranite::ast::nodes::ReturnStatement* returnStatement( this->findReturnStatementInFunction( getBoxNameFunction ) );
	ASSERT_NE( returnStatement, nullptr );
	ASSERT_NE( returnStatement->value, nullptr );
	ASSERT_EQ( returnStatement->value->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& metadataAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *returnStatement->value );
	EXPECT_EQ( metadataAccess.member, "__name__" );
	ASSERT_FALSE( metadataAccess.builtinMetadataValue.has_value() );
	ASSERT_EQ( returnStatement->value->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, MetadataFieldsOnSelfAndParentResolveToEnclosingEntity ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Animal:\n"
		"    public String name\n"
		"public class Dog extends Animal:\n"
		"    public String breed\n"
		"    public function speak( self ) -> String:\n"
		"        return parent.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::ClassDeclaration* dogClass( this->findClass( program, "Dog" ) );
	ASSERT_NE( dogClass, nullptr );
	uranite::ast::nodes::FunctionDeclaration* speakFunction( this->findMethod( dogClass, "speak" ) );
	ASSERT_NE( speakFunction, nullptr );
	uranite::ast::nodes::ReturnStatement* returnStatement( this->findReturnStatementInFunction( speakFunction ) );
	ASSERT_NE( returnStatement, nullptr );
	ASSERT_NE( returnStatement->value, nullptr );
	ASSERT_EQ( returnStatement->value->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& metadataAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *returnStatement->value );
	EXPECT_EQ( metadataAccess.member, "__name__" );
	ASSERT_TRUE( metadataAccess.builtinMetadataValue.has_value() );
	EXPECT_EQ( *metadataAccess.builtinMetadataValue, "Animal" );
	ASSERT_EQ( returnStatement->value->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, MetadataFieldsYieldStringTypeWithCompileTimeValue ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Point:\n"
		"    public I64 coordX\n"
		"public function main() -> Void:\n"
		"    String packageName = Point.__package__\n"
		"    String qualifiedName = Point.__qualified__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::FunctionDeclaration* mainFunction( this->findFunction( program, "main" ) );
	ASSERT_NE( mainFunction, nullptr );
	uranite::ast::nodes::VariableStatement* packageVariable( this->findVariableInFunction( mainFunction, "packageName" ) );
	ASSERT_NE( packageVariable, nullptr );
	ASSERT_NE( packageVariable->initializer, nullptr );
	ASSERT_EQ( packageVariable->initializer->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& packageAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *packageVariable->initializer );
	EXPECT_EQ( packageAccess.member, "__package__" );
	ASSERT_TRUE( packageAccess.builtinMetadataValue.has_value() );
	ASSERT_EQ( packageVariable->initializer->semanticType->kind, uranite::semantic::Type::Kind::String );
	uranite::ast::nodes::VariableStatement* qualifiedVariable( this->findVariableInFunction( mainFunction, "qualifiedName" ) );
	ASSERT_NE( qualifiedVariable, nullptr );
	ASSERT_NE( qualifiedVariable->initializer, nullptr );
	ASSERT_EQ( qualifiedVariable->initializer->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& qualifiedAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *qualifiedVariable->initializer );
	EXPECT_EQ( qualifiedAccess.member, "__qualified__" );
	ASSERT_TRUE( qualifiedAccess.builtinMetadataValue.has_value() );
	ASSERT_EQ( qualifiedVariable->initializer->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, MetadataFieldOnGenericInstanceYieldsBaseDeclarationName ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box<I64>:\n"
		"    public I64 value\n"
		"public function getBoxName( Box<I64> box ) -> String:\n"
		"    return box.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
	uranite::ast::nodes::FunctionDeclaration* getBoxNameFunction( this->findFunction( program, "getBoxName" ) );
	ASSERT_NE( getBoxNameFunction, nullptr );
	uranite::ast::nodes::ReturnStatement* returnStatement( this->findReturnStatementInFunction( getBoxNameFunction ) );
	ASSERT_NE( returnStatement, nullptr );
	ASSERT_NE( returnStatement->value, nullptr );
	ASSERT_EQ( returnStatement->value->kind, uranite::ast::Node::Kind::MemberAccessExpression );
	uranite::ast::nodes::MemberAccessExpression& metadataAccess = static_cast<uranite::ast::nodes::MemberAccessExpression&>( *returnStatement->value );
	EXPECT_EQ( metadataAccess.member, "__name__" );
	ASSERT_FALSE( metadataAccess.builtinMetadataValue.has_value() );
	ASSERT_EQ( returnStatement->value->semanticType->kind, uranite::semantic::Type::Kind::String );
}

TEST_F( EntityMetadataTest, AssignmentToMetadataFieldIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Point:\n"
		"    public I64 coordX\n"
		"public function main() -> Void:\n"
		"    Point.__name__ = \"Other\"\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReadonlyError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "cannot assign to read-only metadata field" ) != std::string::npos ) {
				foundReadonlyError = true;
			}
		}
	}
	EXPECT_TRUE( foundReadonlyError );
}

TEST_F( EntityMetadataTest, UserDeclaredClassNamedMetadataNameIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class __name__:\n"
		"    public I64 coordX\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReservedError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "reserved builtin metadata name" ) != std::string::npos ) {
				foundReservedError = true;
			}
		}
	}
	EXPECT_TRUE( foundReservedError );
}

TEST_F( EntityMetadataTest, UserDeclaredFunctionNamedMetadataNameIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function __qualified__( Point point ) -> String:\n"
		"    return point.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReservedError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "reserved builtin metadata name" ) != std::string::npos ) {
				foundReservedError = true;
			}
		}
	}
	EXPECT_TRUE( foundReservedError );
}

TEST_F( EntityMetadataTest, UserDeclaredMethodNamedMetadataNameIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box:\n"
		"    public I64 value\n"
		"    public function __package__( self ) -> String:\n"
		"        return self.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReservedError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "reserved builtin metadata name" ) != std::string::npos ) {
				foundReservedError = true;
			}
		}
	}
	EXPECT_TRUE( foundReservedError );
}

TEST_F( EntityMetadataTest, UserDeclaredFieldNamedMetadataNameIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box:\n"
		"    public I64 __name__\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReservedError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "reserved builtin metadata name" ) != std::string::npos ) {
				foundReservedError = true;
			}
		}
	}
	EXPECT_TRUE( foundReservedError );
}

TEST_F( EntityMetadataTest, UserDeclaredEnumVariantNamedMetadataNameIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"enum Color:\n"
		"    unit Red\n"
		"    unit __qualified__\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReservedError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "reserved builtin metadata name" ) != std::string::npos ) {
				foundReservedError = true;
			}
		}
	}
	EXPECT_TRUE( foundReservedError );
}

TEST_F( EntityMetadataTest, UserDeclaredTypeAliasNamedMetadataNameIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public type __name__ = I64\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReservedError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "reserved builtin metadata name" ) != std::string::npos ) {
				foundReservedError = true;
			}
		}
	}
	EXPECT_TRUE( foundReservedError );
}

TEST_F( EntityMetadataTest, UserDeclaredConstantNamedMetadataNameIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public const I64 __name__ = 1\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundReservedError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "reserved builtin metadata name" ) != std::string::npos ) {
				foundReservedError = true;
			}
		}
	}
	EXPECT_TRUE( foundReservedError );
}

TEST_F( EntityMetadataTest, MetadataMethodCallIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box:\n"
		"    public I64 value\n"
		"public function main() -> Void:\n"
		"    String n = Box.__name__()\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
	bool foundCallableError( false );
	for( const uranite::diagnostic::Diagnostic& diagnosticEntry : this->diagnostic.diagnostics() ) {
		if( diagnosticEntry.level == uranite::diagnostic::Level::Error ) {
			if( diagnosticEntry.messages.find( "metadata fields are not callable" ) != std::string::npos ) {
				foundCallableError = true;
			}
		}
	}
	EXPECT_TRUE( foundCallableError );
}

TEST_F( EntityMetadataTest, MetadataAccessOnCallResultReceiverLowersToHIRStringLiteral ) {
	uranite::diagnostic::Engine diagnostic { 100, 100 };
	diagnostic.setConsolPrintable( false );
	uranite::lexer::Lexer lexer( "package testing\n"
		"\n"
		"public class Box<I64>:\n"
		"    public I64 value\n"
		"    public function getSelf( self ) -> Box<I64>:\n"
		"        return self\n"
		"public function getBoxName( Box<I64> box ) -> String:\n"
		"    return box.getSelf().__name__\n"
		, "test.urn", diagnostic );
	std::vector<uranite::token::Token> tokens( lexer.tokenize() );
	uranite::parser::Parser parser( tokens, diagnostic );
	uranite::ast::nodes::ProgramSharedPointer program( parser.parse() );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( diagnostic );
	bool analyzedOk( analyzer.analyze( *program ) );
	ASSERT_TRUE( analyzedOk );
	uranite::ir::hir::HIRLowering lowering( analyzer, diagnostic );
	std::shared_ptr<uranite::ir::hir::HIRModule> hirModule( lowering.lower( *program ) );
	ASSERT_NE( hirModule, nullptr );
	ASSERT_EQ( hirModule->functionDefinitions.size(), 1 );
	ASSERT_NE( hirModule->functionDefinitions[0]->functionBody, nullptr );
	ASSERT_EQ( hirModule->functionDefinitions[0]->functionBody->blockStatements.size(), 1 );
	ASSERT_EQ( hirModule->functionDefinitions[0]->functionBody->blockStatements[0]->nodeKind, uranite::ir::hir::HIRNodeKind::Return );
	uranite::ir::hir::HIRReturn& hirReturn = static_cast<uranite::ir::hir::HIRReturn&>( *hirModule->functionDefinitions[0]->functionBody->blockStatements[0] );
	ASSERT_NE( hirReturn.returnValueExpression, nullptr );
	ASSERT_EQ( hirReturn.returnValueExpression->nodeKind, uranite::ir::hir::HIRNodeKind::FieldAccess );
	uranite::ir::hir::HIRFieldAccess& fieldAccess = static_cast<uranite::ir::hir::HIRFieldAccess&>( *hirReturn.returnValueExpression );
	EXPECT_EQ( fieldAccess.fieldName, "__name__" );
}

TEST_F( EntityMetadataTest, SelfMetadataOutsideTypeContextIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function main() -> String:\n"
		"    return self.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
}

TEST_F( EntityMetadataTest, ParentMetadataWithoutSuperclassIsRejected ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Point:\n"
		"    public I64 coordX\n"
		"    public function describe( self ) -> String:\n"
		"        return parent.__name__\n"
	) );
	ASSERT_NE( program, nullptr );
	bool analyzedOk( this->analyze( program ) );
	EXPECT_FALSE( analyzedOk );
	ASSERT_TRUE( this->diagnostic.hasErrors() );
}
