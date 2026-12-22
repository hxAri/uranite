
//
// @author hxAri (hxari)
// @create 2026-11-24 00:00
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
#include "uranite/lexer/lexer.hpp"
#include "uranite/lookup/source.hpp"
#include "uranite/parser/parser.hpp"
#include "uranite/semantic/analyzer.hpp"
#include "uranite/semantic/symbol.hpp"
#include "uranite/token/token.hpp"

class FrontendFixesTest : public ::testing::Test {
	
	protected:
		
		uranite::diagnostic::Engine diagnostic { 100, 100 };
		
		uranite::ast::nodes::ProgramSharedPointer parse( const std::string& code ) {
			this->diagnostic.setConsolPrintable( false );
			uranite::lexer::Lexer lexer( code, "test.urn", this->diagnostic );
			uranite::parser::Parser parser( lexer.tokenize(), this->diagnostic );
			return parser.parse();
		}
		
		bool analyze( uranite::ast::nodes::ProgramSharedPointer program ) {
			this->diagnostic.setConsolPrintable( false );
			uranite::semantic::Analyzer analyzer( this->diagnostic );
			return analyzer.analyze( *program );
		}
		
		bool hasDiagnosticMentioning( const std::string& fragment ) {
			for( const uranite::diagnostic::Diagnostic& diagnostic : this->diagnostic.diagnostics() ) {
				if( diagnostic.messages.find( fragment ) != std::string::npos ) {
					return true;
				}
			}
			return false;
		}
		
		uranite::semantic::Analyzer analyzeWithAnalyzer( uranite::ast::nodes::ProgramSharedPointer program ) {
			this->diagnostic.setConsolPrintable( false );
			uranite::semantic::Analyzer analyzer( this->diagnostic );
			analyzer.analyze( *program );
			return analyzer;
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
		
		uranite::ast::nodes::VariableStatement* findVariableInFunction( uranite::ast::nodes::FunctionDeclaration* functionDeclaration, const std::string& name ) {
			if( functionDeclaration == nullptr ) {
				return nullptr;
			}
			for( uranite::ast::nodes::StatementSharedPointer& statement : functionDeclaration->body ) {
				if( statement != nullptr && statement->kind == uranite::ast::Node::Kind::VariableStatement ) {
					uranite::ast::nodes::VariableStatement* variableStatement = static_cast<uranite::ast::nodes::VariableStatement*>( statement.get() );
					if( variableStatement->name == name ) {
						return variableStatement;
					}
				}
			}
			return nullptr;
		}
		
};

TEST_F( FrontendFixesTest, LocalVariableSourcePointsToName ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function main() -> Void:\n"
		"    I64 total = 0\n"
		"    total = 1\n"
	) );
	ASSERT_NE( program, nullptr );
	uranite::ast::nodes::FunctionDeclaration* functionDeclaration = this->findFunction( program, "main" );
	ASSERT_NE( functionDeclaration, nullptr );
	uranite::ast::nodes::VariableStatement* variableStatement = this->findVariableInFunction( functionDeclaration, "total" );
	ASSERT_NE( variableStatement, nullptr );
	ASSERT_NE( variableStatement->source, nullptr );
	ASSERT_NE( variableStatement->nameSource, nullptr );
	EXPECT_EQ( variableStatement->source->location->line, variableStatement->nameSource->location->line );
	EXPECT_EQ( variableStatement->source->location->column, variableStatement->nameSource->location->column );
	EXPECT_EQ( variableStatement->nameSource->location->line, 4u );
}

TEST_F( FrontendFixesTest, LocalVariableSymbolSourcePointsToName ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function main() -> Void:\n"
		"    I64 total = 0\n"
		"    total = 1\n"
	) );
	ASSERT_NE( program, nullptr );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	this->diagnostic.setConsolPrintable( false );
	analyzer.analyze( *program );
	uranite::ast::nodes::FunctionDeclaration* functionDeclaration = this->findFunction( program, "main" );
	ASSERT_NE( functionDeclaration, nullptr );
	// Find the identifier expression "total" in "total = 1" assignment
	uranite::ast::nodes::IdentifierExpression* totalIdentifier = nullptr;
	for( uranite::ast::nodes::StatementSharedPointer& statement : functionDeclaration->body ) {
		if( statement != nullptr && statement->kind == uranite::ast::Node::Kind::AssignmentStatement ) {
			uranite::ast::nodes::AssignStatement* assignStatement = static_cast<uranite::ast::nodes::AssignStatement*>( statement.get() );
			if( assignStatement->target != nullptr && assignStatement->target->kind == uranite::ast::Node::Kind::IdentifierExpression ) {
				totalIdentifier = static_cast<uranite::ast::nodes::IdentifierExpression*>( assignStatement->target.get() );
			}
		}
	}
	ASSERT_NE( totalIdentifier, nullptr );
	ASSERT_NE( totalIdentifier->resolvedSymbol, nullptr );
	ASSERT_NE( totalIdentifier->resolvedSymbol->source, nullptr );
	EXPECT_EQ( totalIdentifier->resolvedSymbol->source->location->line, 4u );
}

TEST_F( FrontendFixesTest, MemberAccessHasMemberSourceAndResolvedSymbol ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class User:\n"
		"    public String name\n"
		"    public function User( self, String name ) -> Void:\n"
		"        self.name = name\n"
		"\n"
		"public function main() -> Void:\n"
		"    User user = new User( \"alice\" )\n"
		"    String n = user.name\n"
	) );
	ASSERT_NE( program, nullptr );
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	analyzer.analyze( *program );
	uranite::ast::nodes::FunctionDeclaration* functionDeclaration = this->findFunction( program, "main" );
	ASSERT_NE( functionDeclaration, nullptr );
	uranite::ast::nodes::MemberAccessExpression* memberAccess = nullptr;
	for( uranite::ast::nodes::StatementSharedPointer& statement : functionDeclaration->body ) {
		if( statement != nullptr && statement->kind == uranite::ast::Node::Kind::VariableStatement ) {
			uranite::ast::nodes::VariableStatement* variableStatement = static_cast<uranite::ast::nodes::VariableStatement*>( statement.get() );
			if( variableStatement->name == "n" && variableStatement->initializer != nullptr &&
				variableStatement->initializer->kind == uranite::ast::Node::Kind::MemberAccessExpression ) {
				memberAccess = static_cast<uranite::ast::nodes::MemberAccessExpression*>( variableStatement->initializer.get() );
			}
		}
	}
	ASSERT_NE( memberAccess, nullptr );
	ASSERT_NE( memberAccess->memberSource, nullptr );
	EXPECT_EQ( memberAccess->member, "name" );
	EXPECT_NE( memberAccess->resolvedMemberSymbol, nullptr );
	EXPECT_EQ( memberAccess->resolvedMemberSymbol->name, "name" );
}

TEST_F( FrontendFixesTest, MethodCallHasMemberSourceAndResolvedSymbol ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class User:\n"
		"    public String name\n"
		"    public function User( self, String name ) -> Void:\n"
		"        self.name = name\n"
		"    public function getName( self ) -> String:\n"
		"        return self.name\n"
		"\n"
		"public function main() -> Void:\n"
		"    User user = new User( \"alice\" )\n"
		"    String n = user.getName()\n"
	) );
	ASSERT_NE( program, nullptr );
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	analyzer.analyze( *program );
	uranite::ast::nodes::FunctionDeclaration* functionDeclaration = this->findFunction( program, "main" );
	ASSERT_NE( functionDeclaration, nullptr );
	uranite::ast::nodes::MethodCallExpression* methodCall = nullptr;
	for( uranite::ast::nodes::StatementSharedPointer& statement : functionDeclaration->body ) {
		if( statement != nullptr && statement->kind == uranite::ast::Node::Kind::VariableStatement ) {
			uranite::ast::nodes::VariableStatement* variableStatement = static_cast<uranite::ast::nodes::VariableStatement*>( statement.get() );
			if( variableStatement->name == "n" && variableStatement->initializer != nullptr &&
				variableStatement->initializer->kind == uranite::ast::Node::Kind::MethodCallExpression ) {
				methodCall = static_cast<uranite::ast::nodes::MethodCallExpression*>( variableStatement->initializer.get() );
			}
		}
	}
	ASSERT_NE( methodCall, nullptr );
	ASSERT_NE( methodCall->memberSource, nullptr );
	EXPECT_EQ( methodCall->method, "getName" );
	EXPECT_NE( methodCall->resolvedMemberSymbol, nullptr );
	EXPECT_EQ( methodCall->resolvedMemberSymbol->name, "getName" );
}

TEST_F( FrontendFixesTest, ChainedCallFieldAccessParsesAndResolves ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class User:\n"
		"    public String name\n"
		"    public function User( self, String name ) -> Void:\n"
		"        self.name = name\n"
		"    public function getName( self ) -> String:\n"
		"        return self.name\n"
		"\n"
		"public function getUser() -> User:\n"
		"    return new User( \"alice\" )\n"
		"\n"
		"public function main() -> Void:\n"
		"    String a = getUser().name\n"
		"    String b = getUser().getName()\n"
	) );
	ASSERT_NE( program, nullptr );
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	bool ok = analyzer.analyze( *program );
	EXPECT_TRUE( ok );
}

TEST_F( FrontendFixesTest, DeferBlockResolvesSymbols ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function main() -> Void:\n"
		"    I64 x = 1\n"
		"    defer:\n"
		"        x = x + 1\n"
	) );
	ASSERT_NE( program, nullptr );
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	bool ok = analyzer.analyze( *program );
	EXPECT_TRUE( ok );
	uranite::ast::nodes::FunctionDeclaration* functionDeclaration = this->findFunction( program, "main" );
	ASSERT_NE( functionDeclaration, nullptr );
	uranite::ast::nodes::DeferStatement* deferStatement = nullptr;
	for( uranite::ast::nodes::StatementSharedPointer& statement : functionDeclaration->body ) {
		if( statement != nullptr && statement->kind == uranite::ast::Node::Kind::DeferStatement ) {
			deferStatement = static_cast<uranite::ast::nodes::DeferStatement*>( statement.get() );
		}
	}
	ASSERT_NE( deferStatement, nullptr );
	ASSERT_NE( deferStatement->body, nullptr );
	if( deferStatement->body->kind == uranite::ast::Node::Kind::BlockStatement ) {
		uranite::ast::nodes::BlockStatement* block = static_cast<uranite::ast::nodes::BlockStatement*>( deferStatement->body.get() );
		ASSERT_FALSE( block->statements.empty() );
		uranite::ast::nodes::StatementSharedPointer& innerStmt = block->statements[0];
		ASSERT_NE( innerStmt, nullptr );
		if( innerStmt->kind == uranite::ast::Node::Kind::AssignmentStatement ) {
			uranite::ast::nodes::AssignStatement* assign = static_cast<uranite::ast::nodes::AssignStatement*>( innerStmt.get() );
			ASSERT_NE( assign->target, nullptr );
			if( assign->target->kind == uranite::ast::Node::Kind::IdentifierExpression ) {
				uranite::ast::nodes::IdentifierExpression* ident = static_cast<uranite::ast::nodes::IdentifierExpression*>( assign->target.get() );
				EXPECT_NE( ident->resolvedSymbol, nullptr );
			}
		}
	}
}

TEST_F( FrontendFixesTest, CompletionOnMemberAccess ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class User:\n"
		"    public String name\n"
		"    public function User( self, String name ) -> Void:\n"
		"        self.name = name\n"
		"    public function getName( self ) -> String:\n"
		"        return self.name\n"
		"\n"
		"public function main() -> Void:\n"
		"    User user = new User( \"alice\" )\n"
		"    user.\n"
	) );
	ASSERT_NE( program, nullptr );
	// set completion position at "user." on line 12, after the dot
	uranite::lookup::SourceSharedPointer completionSource = std::make_shared<uranite::lookup::Source>();
	completionSource->location->line = 12;
	completionSource->location->column = 10;
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	analyzer.setCompletionPosition( completionSource );
	analyzer.analyze( *program );
	bool hasName = false;
	bool hasGetName = false;
	for( const uranite::semantic::CompletionItem& item : analyzer.completions() ) {
		if( item.label == "name" ) hasName = true;
		if( item.label == "getName" ) hasGetName = true;
	}
	EXPECT_TRUE( hasName );
	EXPECT_TRUE( hasGetName );
}

TEST_F( FrontendFixesTest, CompletionOnSelfMemberAccess ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class User:\n"
		"    public String name\n"
		"    public function User( self, String name ) -> Void:\n"
		"        self.\n"
	) );
	ASSERT_NE( program, nullptr );
	uranite::lookup::SourceSharedPointer completionSource = std::make_shared<uranite::lookup::Source>();
	completionSource->location->line = 6;
	completionSource->location->column = 14;
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	analyzer.setCompletionPosition( completionSource );
	analyzer.analyze( *program );
	bool hasName = false;
	for( const uranite::semantic::CompletionItem& item : analyzer.completions() ) {
		if( item.label == "name" ) hasName = true;
	}
	EXPECT_TRUE( hasName );
}

TEST_F( FrontendFixesTest, CompletionOnParentMemberAccess ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Base:\n"
		"    public String name\n"
		"    public function Base( self, String name ) -> Void:\n"
		"        self.name = name\n"
		"    public function getName( self ) -> String:\n"
		"        return self.name\n"
		"\n"
		"public class Child extends Base:\n"
		"    public function Child( self, String name ) -> Void:\n"
		"        parent( name )\n"
		"    public function who( self ) -> String:\n"
		"        return parent.\n"
	) );
	ASSERT_NE( program, nullptr );
	uranite::lookup::SourceSharedPointer completionSource = std::make_shared<uranite::lookup::Source>();
	completionSource->location->line = 14;
	completionSource->location->column = 23;
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	analyzer.setCompletionPosition( completionSource );
	analyzer.analyze( *program );
	bool hasGetName = false;
	bool hasName = false;
	std::string labels;
	for( const uranite::semantic::CompletionItem& item : analyzer.completions() ) {
		labels += item.label + ",";
		if( item.label == "getName" ) hasGetName = true;
		if( item.label == "name" ) hasName = true;
	}
	EXPECT_TRUE( hasGetName || hasName ) << labels;
}

TEST_F( FrontendFixesTest, CompletionOnGenericTypeArgument ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Box<T>:\n"
		"    public T value\n"
		"\n"
		"public function main() -> Void:\n"
		"    Box<String> box\n"
	) );
	ASSERT_NE( program, nullptr );
	uranite::lookup::SourceSharedPointer completionSource = std::make_shared<uranite::lookup::Source>();
	completionSource->location->line = 7;
	completionSource->location->column = 10;
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	analyzer.setCompletionPosition( completionSource );
	analyzer.analyze( *program );
	EXPECT_FALSE( analyzer.completions().empty() );
}

TEST_F( FrontendFixesTest, UndefinedThisReceiverReportsSemanticError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Foo:\n"
		"    public function addBits( self, I64 value ) -> Void:\n"
		"        return\n"
		"    public function broken( self ) -> Void:\n"
		"        this.addBits( 1 )\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "undefined identifier \"this\"" ) );
}

TEST_F( FrontendFixesTest, UndefinedUnknownReceiverReportsSemanticError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Foo:\n"
		"    public function addBits( self, I64 value ) -> Void:\n"
		"        return\n"
		"    public function broken( self ) -> Void:\n"
		"        unknownObj.addBits( 1 )\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "undefined identifier \"unknownObj\"" ) );
}

TEST_F( FrontendFixesTest, MisspelledSelfReceiverReportsSemanticError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Foo:\n"
		"    public function addBits( self, I64 value ) -> Void:\n"
		"        return\n"
		"    public function broken( self ) -> Void:\n"
		"        slef.addBits( 1 )\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "undefined identifier \"slef\"" ) );
}

TEST_F( FrontendFixesTest, UndefinedReceiverMemberAccessReportsSemanticError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Foo:\n"
		"    public I64 counter\n"
		"    public function broken( self ) -> I64:\n"
		"        return this.counter + unknownObj.counter\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "undefined identifier \"this\"" ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "undefined identifier \"unknownObj\"" ) );
}

TEST_F( FrontendFixesTest, ValidReceiverFormsAnalyzeCleanly ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public enum Color:\n"
		"    unit Red\n"
		"    unit Green\n"
		"public class Base:\n"
		"    public function Base( self ) -> Void:\n"
		"        return\n"
		"    public function baseMethod( self ) -> I64:\n"
		"        return 7\n"
		"public class Derived extends Base:\n"
		"    public function Derived( self ) -> Void:\n"
		"        parent()\n"
		"    public function getSelf( self ) -> Derived:\n"
		"        return self\n"
		"    public function broken( self ) -> I64:\n"
		"        return self.getSelf().baseMethod()\n"
		"public function main() -> Void:\n"
		"    Derived derived = new Derived()\n"
		"    derived.broken()\n"
		"    Color.Green\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
}

TEST_F( FrontendFixesTest, PromotedParameterConflictingWithParentFieldReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Parent:\n"
		"    public I64 x\n"
		"    public function Parent( self ) -> Void:\n"
		"        self.x = 1\n"
		"public class Child extends Parent:\n"
		"    public function Child( self, public I64 x ) -> Void:\n"
		"        parent()\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "promoted parameter \"x\" conflicts" ) );
}

TEST_F( FrontendFixesTest, PromotedParameterConflictingWithDeclaredFieldReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Duplicate:\n"
		"    public I64 x\n"
		"    public function Duplicate( self, public I64 x ) -> Void:\n"
		"        return\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "promoted parameter \"x\" conflicts" ) );
}

TEST_F( FrontendFixesTest, PromotedParameterInEnumMethodReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public enum Kind:\n"
		"    unit Alpha\n"
		"    public function Kind( self, public I64 code ) -> Void:\n"
		"        return\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "constructor promotion is not allowed in enum method" ) );
}

TEST_F( FrontendFixesTest, StructConstructorPromotionAnalyzes ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public struct Point:\n"
		"    public function Point( self, public I64 x, public I64 y ) -> Void:\n"
		"        return\n"
		"    public function total( self ) -> I64:\n"
		"        return x + y\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
}

TEST_F( FrontendFixesTest, StructUninitializedFieldReadReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public struct Point:\n"
		"    public I64 x\n"
		"    public function Point( self ) -> Void:\n"
		"        return\n"
		"    public function get( self ) -> I64:\n"
		"        return self.x\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "use of uninitialized field \"x\"" ) );
}

TEST_F( FrontendFixesTest, StructAssignedFieldReadAnalyzes ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public struct Point:\n"
		"    public I64 x\n"
		"    public function Point( self ) -> Void:\n"
		"        self.x = 1\n"
		"    public function get( self ) -> I64:\n"
		"        return self.x\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
}

TEST_F( FrontendFixesTest, PropertyCalledWithParenthesesReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Counter:\n"
		"    public function Counter( self ) -> Void:\n"
		"        return\n"
		"    public property value( self ) -> I64:\n"
		"        return 1\n"
		"public function main() -> Void:\n"
		"    Counter counter = new Counter()\n"
		"    counter.value()\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "property \"value\" cannot be called" ) );
}

TEST_F( FrontendFixesTest, StructPropertyCalledWithParenthesesReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public struct Point:\n"
		"    public I64 x\n"
		"    public function Point( self ) -> Void:\n"
		"        self.x = 1\n"
		"    public property doubled( self ) -> I64:\n"
		"        return self.x\n"
		"public function main() -> Void:\n"
		"    Point point = new Point()\n"
		"    point.doubled()\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "property \"doubled\" cannot be called" ) );
}

TEST_F( FrontendFixesTest, EnumPropertyCalledWithParenthesesReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public enum Kind:\n"
		"    unit Alpha\n"
		"    public property code( self ) -> I64:\n"
		"        return 1\n"
		"public function main() -> Void:\n"
		"    Kind kind = Kind.Alpha\n"
		"    kind.code()\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "property \"code\" cannot be called" ) );
}

TEST_F( FrontendFixesTest, InterfacePropertyCalledWithParenthesesReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public interface Valued:\n"
		"    public property value( self ) -> I64\n"
		"public class Item implements Valued:\n"
		"    public function Item( self ) -> Void:\n"
		"        return\n"
		"    public property value( self ) -> I64:\n"
		"        return 7\n"
		"public function main() -> Void:\n"
		"    Valued valued = new Item()\n"
		"    valued.value()\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "property \"value\" cannot be called" ) );
}

TEST_F( FrontendFixesTest, PropertyWithParametersReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Indexed:\n"
		"    public function Indexed( self ) -> Void:\n"
		"        return\n"
		"    public property at( self, I64 index ) -> I64:\n"
		"        return index\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "property \"at\" must not declare parameters" ) );
}

TEST_F( FrontendFixesTest, PropertyAssignmentReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Counter:\n"
		"    public function Counter( self ) -> Void:\n"
		"        return\n"
		"    public property value( self ) -> I64:\n"
		"        return 1\n"
		"public function main() -> Void:\n"
		"    Counter counter = new Counter()\n"
		"    counter.value = 9\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "cannot assign to property \"value\"" ) );
}

TEST_F( FrontendFixesTest, StructPropertyAssignmentReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public struct Point:\n"
		"    public I64 x\n"
		"    public function Point( self ) -> Void:\n"
		"        self.x = 1\n"
		"    public property doubled( self ) -> I64:\n"
		"        return self.x\n"
		"public function main() -> Void:\n"
		"    Point point = new Point()\n"
		"    point.doubled = 2\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "cannot assign to property \"doubled\"" ) );
}

TEST_F( FrontendFixesTest, ModuleImportScopeRestrictsUnimportedSymbols ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function main() -> Void:\n"
		"    allowedHelper()\n"
		"    hiddenHelper()\n"
	) );
	ASSERT_NE( program, nullptr );
	this->diagnostic.setConsolPrintable( false );
	uranite::semantic::Analyzer analyzer( this->diagnostic );
	uranite::semantic::ModuleImportScope importScope;
	importScope.identifiers.insert( "main" );
	importScope.identifiers.insert( "allowedHelper" );
	importScope.identifiers.insert( "Void" );
	std::unordered_map<std::string, uranite::semantic::ModuleImportScope> moduleImportScopes;
	moduleImportScopes["test.urn"] = importScope;
	analyzer.setModuleImportScopes( moduleImportScopes );
	uranite::lookup::SourceSharedPointer helperSource = std::make_shared<uranite::lookup::Source>();
	helperSource->filename = "helper.urn";
	uranite::semantic::TypeSharedPointer helperType = analyzer.types().makeFunction(
		std::vector<uranite::semantic::TypeSharedPointer>(),
		analyzer.types().getVoid()
	);
	std::unordered_map<std::string, std::vector<uranite::semantic::SymbolSharedPointer>> moduleSymbols;
	moduleSymbols["allowedHelper"].push_back( std::make_shared<uranite::semantic::Symbol>(
		"allowedHelper", uranite::semantic::Symbol::Kind::Function, helperSource, helperType ) );
	moduleSymbols["hiddenHelper"].push_back( std::make_shared<uranite::semantic::Symbol>(
		"hiddenHelper", uranite::semantic::Symbol::Kind::Function, helperSource, helperType ) );
	analyzer.importModuleSymbols( moduleSymbols );
	EXPECT_FALSE( analyzer.analyze( *program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "undefined identifier \"hiddenHelper\"" ) );
}

TEST_F( FrontendFixesTest, PointerDeclarationAndCastsAnalyze ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function main() -> Void:\n"
		"    I64 value = 42\n"
		"    *I64 pointer = &value as *I64\n"
		"    *Void erased = pointer as *Void\n"
		"    *I64 restored = erased as *I64\n"
		"    *I64 nullPointer = 0 as *I64\n"
		"    return\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
}

TEST_F( FrontendFixesTest, DoublePointerParameterAnalyzes ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function readAt( **I64 base ) -> I64:\n"
		"    unsafe:\n"
		"        return *( *base + 1 )\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
}

TEST_F( FrontendFixesTest, ReferencePassedToPointerParameterReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public function takePtr( *I64 value ) -> Void:\n"
		"    return\n"
		"public function main() -> Void:\n"
		"    I64 value = 42\n"
		"    takePtr( &value )\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
}

TEST_F( FrontendFixesTest, DeclaredIdentifierNamedThisIsAccepted ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Foo:\n"
		"    public function broken( self, I64 this ) -> I64:\n"
		"        return this\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_TRUE( this->analyze( program ) );
}

TEST_F( FrontendFixesTest, PromotedParameterInRegularMethodReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public class Regular:\n"
		"    public function Regular( self ) -> Void:\n"
		"        return\n"
		"    public function update( self, public I64 value ) -> Void:\n"
		"        return\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "constructor promotion is not allowed in method \"update\"" ) );
}

TEST_F( FrontendFixesTest, PromotedParameterInRegularStructMethodReportsError ) {
	uranite::ast::nodes::ProgramSharedPointer program( this->parse(
		"package testing\n"
		"\n"
		"public struct Pair:\n"
		"    public function Pair( self ) -> Void:\n"
		"        return\n"
		"    public function update( self, public I64 value ) -> Void:\n"
		"        return\n"
	) );
	ASSERT_NE( program, nullptr );
	EXPECT_FALSE( this->analyze( program ) );
	EXPECT_TRUE( this->hasDiagnosticMentioning( "constructor promotion is not allowed in method \"update\"" ) );
}
