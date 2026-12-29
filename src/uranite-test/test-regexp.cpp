
//
// @author hxAri (hxari)
// @create 2026-12-29 00:00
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

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <gtest/gtest.h>

#include "uranite/diagnostic/diagnostic.hpp"
#include "uranite/lexer/lexer.hpp"
#include "uranite/token/token.hpp"

/**
 * @class RegexpTest
 * @brief Fixture for regex literal lexing, compile-time validation,
 * and runtime literal execution tests.
 */
class RegexpTest : public ::testing::Test {

	protected:

		struct CompileResult {
			std::string output;
			int status;
		};

		uranite::diagnostic::Engine diagnostic { 0, 0 };
		std::string compiler;
		std::string temporary = "/tmp/uranite-test-regexp";

		void SetUp() override {
			this->compiler = "./build/uranite";
			system( fmt::format( "mkdir -p {}", this->temporary ).c_str() );
		}

		void TearDown() override {
			system( fmt::format( "rm -rf {}", this->temporary ).c_str() );
		}

		std::vector<uranite::token::Token> tokenize( const std::string& code ) {
			uranite::lexer::Lexer lexer( code, "test-regexp-lex.urn", this->diagnostic );
			return lexer.tokenize();
		}

		void writeSource( const std::string& code ) {
			std::ofstream sourceFile( fmt::format( "{}/test-regexp.urn", this->temporary ) );
			sourceFile << code;
		}

		CompileResult runCmd( const std::string& cmd ) {
			CompileResult result;
			FILE* pipe = popen( cmd.c_str(), "r" );
			if( pipe == nullptr ) {
				result.status = -1;
				return result;
			}
			char buffer[256];
			while( fgets( buffer, sizeof( buffer ), pipe ) != nullptr ) {
				result.output += buffer;
			}
			result.status = pclose( pipe );
			result.status = WEXITSTATUS( result.status );
			return result;
		}

		CompileResult compileOnly( const std::string& code ) {
			this->writeSource( code );
			return this->runCmd( fmt::format(
				"{} {}/test-regexp.urn -o {}/out 2>&1",
				this->compiler, this->temporary, this->temporary
			) );
		}

		CompileResult compileAndRun( const std::string& code ) {
			CompileResult compileResult = this->compileOnly( code );
			if( compileResult.status != 0 ) {
				return compileResult;
			}
			return this->runCmd( fmt::format( "{}/out 2>&1", this->temporary ) );
		}

};

TEST_F( RegexpTest, LiteralWithFlagsTokenizesAsOneToken ) {
	std::vector<uranite::token::Token> tokens = this->tokenize( "RegExp r = /abc/gi\n" );
	bool foundRegexToken = false;
	for( const uranite::token::Token& currentToken : tokens ) {
		if( currentToken.type == uranite::token::Type::LiteralRegex ) {
			foundRegexToken = true;
			EXPECT_EQ( currentToken.value, "abc" );
			EXPECT_EQ( currentToken.flags, "gi" );
		}
		if( currentToken.type == uranite::token::Type::Identifier ) {
			EXPECT_NE( currentToken.value, "gi" );
		}
	}
	EXPECT_TRUE( foundRegexToken );
	EXPECT_FALSE( this->diagnostic.hasErrors() );
}

TEST_F( RegexpTest, EscapedSlashAndCharClassLexing ) {
	std::vector<uranite::token::Token> tokens = this->tokenize( "x = /a\\/b/\ny = /[a/b]+/\nz = /[\\]]/\n" );
	std::vector<std::string> regexPatterns;
	for( const uranite::token::Token& currentToken : tokens ) {
		if( currentToken.type == uranite::token::Type::LiteralRegex ) {
			regexPatterns.push_back( currentToken.value );
		}
	}
	ASSERT_EQ( regexPatterns.size(), 3u );
	EXPECT_EQ( regexPatterns[0], "a\\/b" );
	EXPECT_EQ( regexPatterns[1], "[a/b]+" );
	EXPECT_EQ( regexPatterns[2], "[\\]]" );
	EXPECT_FALSE( this->diagnostic.hasErrors() );
}

TEST_F( RegexpTest, DivisionStaysDivision ) {
	std::vector<uranite::token::Token> spacedTokens = this->tokenize( "a / b\n" );
	bool foundSpacedSlash = false;
	for( const uranite::token::Token& currentToken : spacedTokens ) {
		if( currentToken.type == uranite::token::Type::Slash ) {
			foundSpacedSlash = true;
		}
	}
	EXPECT_TRUE( foundSpacedSlash );
	uranite::diagnostic::Engine secondDiagnostic { 0, 0 };
	uranite::lexer::Lexer secondLexer( "(a + b) / 2\n", "test-regexp-division.urn", secondDiagnostic );
	std::vector<uranite::token::Token> parenTokens = secondLexer.tokenize();
	bool foundParenSlash = false;
	bool foundParenRegex = false;
	for( const uranite::token::Token& currentToken : parenTokens ) {
		if( currentToken.type == uranite::token::Type::Slash ) {
			foundParenSlash = true;
		}
		if( currentToken.type == uranite::token::Type::LiteralRegex ) {
			foundParenRegex = true;
		}
	}
	EXPECT_TRUE( foundParenSlash );
	EXPECT_FALSE( foundParenRegex );
}

TEST_F( RegexpTest, UnknownAndDuplicateFlagsAreLexErrors ) {
	this->tokenize( "x = /a/z\n" );
	EXPECT_TRUE( this->diagnostic.hasErrors() );
	uranite::diagnostic::Engine duplicateDiagnostic { 0, 0 };
	uranite::lexer::Lexer duplicateLexer( "x = /a/ii\n", "test-regexp-duplicate.urn", duplicateDiagnostic );
	duplicateLexer.tokenize();
	EXPECT_TRUE( duplicateDiagnostic.hasErrors() );
}

TEST_F( RegexpTest, CompileTimeRejectionOfMalformedLiterals ) {
	const char* malformedPatterns[] = {
		"/[abc/",
		"/(abc/",
		"/a{5,2}/",
		"/\\k<missing>/",
		"/*abc/",
		"/\\q/u"
	};
	for( const char* malformedPattern : malformedPatterns ) {
		std::string badCode = fmt::format(
			"package repro.bad\n"
			"from uranite.regexp.regexp import RegExp\n"
			"public function main() -> I32:\n"
			"    RegExp r = {}\n"
			"    return 0\n",
			malformedPattern
		);
		CompileResult compileResult = this->compileOnly( badCode );
		EXPECT_NE( compileResult.status, 0 ) << "pattern should be rejected: " << malformedPattern;
	}
	std::string unterminatedCode =
		"package repro.bad\n"
		"from uranite.regexp.regexp import RegExp\n"
		"public function main() -> I32:\n"
		"    RegExp r = /abc\n"
		"    return 0\n";
	CompileResult unterminatedResult = this->compileOnly( unterminatedCode );
	EXPECT_NE( unterminatedResult.status, 0 );
	std::string newlineCode =
		"package repro.bad\n"
		"from uranite.regexp.regexp import RegExp\n"
		"public function main() -> I32:\n"
		"    RegExp r = /ab\n"
		"cd/\n"
		"    return 0\n";
	CompileResult newlineResult = this->compileOnly( newlineCode );
	EXPECT_NE( newlineResult.status, 0 );
}

TEST_F( RegexpTest, RuntimeLiteralExecution ) {
	std::string runtimeCode = R"URN(
package repro.runtime
from uranite.collection.array-list import ArrayList
from uranite.io.console import puts
from uranite.regexp.regexp import RegExp
public function makeDigits() -> RegExp:
    """Make a digit regex."""
    return /\d+/
public function main() -> I32:
    """Run runtime literal checks."""
    RegExp hello = /hello/
    Boolean allOk = hello.test( "say hello world" )
    allOk = allOk and /abc/i.test( "ABC" )
    allOk = allOk and /a\/b/.test( "a/b" )
    allOk = allOk and /"x"/.test( "say \"x\" ok" )
    allOk = allOk and makeDigits().find( "a42" ).group() == "42"
    ArrayList<RegExp> regexList = new ArrayList<RegExp>()
    regexList.add( /abc/gi )
    allOk = allOk and regexList.get( 0 ).hasFlag( "g" )
    allOk = allOk and regexList.get( 0 ).test( "ABC" )
    if allOk:
        puts( "runtime-ok" )
        return 0
    puts( "runtime-fail" )
    return 1
)URN";
	CompileResult runResult = this->compileAndRun( runtimeCode );
	EXPECT_EQ( runResult.status, 0 ) << runResult.output;
	EXPECT_NE( runResult.output.find( "runtime-ok" ), std::string::npos );
}

TEST_F( RegexpTest, RuntimeFeatureMatrix ) {
	std::string featureCode = R"URN(
package repro.features
from uranite.io.console import puts
from uranite.regexp.errors import RegExpError
from uranite.regexp.regexp import RegExp
public function main() -> I32:
    """Run the feature matrix."""
    Boolean allOk = new RegExp( "a{2,4}" ).find( "caaab" ).group() == "aaa"
    allOk = allOk and new RegExp( "a.*?b" ).find( "axxbxxb" ).group() == "axxb"
    allOk = allOk and new RegExp( "a*+a" ).test( "aaa" ) == False
    allOk = allOk and new RegExp( "\\bword\\b" ).test( "a word here" )
    allOk = allOk and new RegExp( "\\Aabc\\z" ).test( "abc" )
    allOk = allOk and new RegExp( "(?:ab)+c" ).test( "ababc" )
    allOk = allOk and new RegExp( "(?<w>ab)\\k<w>" ).test( "xxabab" )
    allOk = allOk and new RegExp( "foo(?=bar)" ).test( "foobar" )
    allOk = allOk and new RegExp( "(?<!foo)bar" ).test( "xxbar" )
    allOk = allOk and new RegExp( "(?i:abc)" ).test( "AbC" )
    allOk = allOk and new RegExp( "a.b", "s" ).test( "a\nb" )
    allOk = allOk and new RegExp( "^b", "m" ).test( "a\nb" )
    allOk = allOk and new RegExp( "a b", "x" ).test( "ab" )
    allOk = allOk and new RegExp( "\\u{61}", "u" ).test( "a" )
    allOk = allOk and new RegExp( RegExp.escape( "a.b" ) ).test( "a.b" )
    allOk = allOk and new RegExp( "(a)|(b)" ).find( "b" ).group( 1 ) == None
    allOk = allOk and new RegExp( "(?<u>\\w+)@(\\w+)" ).find( "u@h" ).expand( "$2.${u}" ) == "h.u"
    I64 zeroLenCount = 0
    for Match zeroLenMatch in new RegExp( "x*" ).findAll( "ab" ):
        zeroLenCount = zeroLenCount + 1
    allOk = allOk and zeroLenCount == 3
    I64 fromOffsetCount = 0
    for Match offsetMatch in new RegExp( "\\d+" ).findIter( "a12b34c56", 4 ):
        fromOffsetCount = fromOffsetCount + 1
    allOk = allOk and fromOffsetCount == 2
    Match searched = new RegExp( "\\d+" ).search( "a12b34", 3 )
    allOk = allOk and searched.matched and searched.group() == "34"
    allOk = allOk and new RegExp( "\\d+" ).search( "abc", 0 ).matched == False
    allOk = allOk and new RegExp( "," ).split( "a,b,c", 2 ).get( 1 ) == "b,c"
    if allOk:
        puts( "features-ok" )
        return 0
    puts( "features-fail" )
    return 1
)URN";
	CompileResult runResult = this->compileAndRun( featureCode );
	EXPECT_EQ( runResult.status, 0 ) << runResult.output;
	EXPECT_NE( runResult.output.find( "features-ok" ), std::string::npos );
}

TEST_F( RegexpTest, DualVmRedosBehavior ) {
	std::string redosCode = R"URN(
package repro.redos
from uranite.io.console import puts
from uranite.regexp.errors import RegExpError
from uranite.regexp.regexp import RegExp
public function main() -> I32:
    """Run dual VM checks."""
    String subject = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!"
    RegExp nested = new RegExp( "(a+)+b" )
    Boolean pikeOk = nested.program.requiresBacktracking == False and nested.test( subject ) == False
    RegExp backrefNested = new RegExp( "(a+)+\\1b" )
    Boolean budgetRaised = False
    try:
        Boolean probeOutcome = backrefNested.test( subject )
        budgetRaised = False
    except RegExpError as budgetError:
        budgetRaised = True
    if pikeOk and budgetRaised:
        puts( "redos-ok" )
        return 0
    puts( "redos-fail" )
    return 1
)URN";
	CompileResult runResult = this->compileAndRun( redosCode );
	EXPECT_EQ( runResult.status, 0 ) << runResult.output;
	EXPECT_NE( runResult.output.find( "redos-ok" ), std::string::npos );
}
