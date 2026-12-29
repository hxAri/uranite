
//
// @author hxAri (hxari)
// @create 2025-02-24 15:15
// @update 2026-06-17 20:03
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

#include "uranite/diagnostic/diagnostic.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "fmt/core.h"
#include "fmt/color.h"

namespace uranite::diagnostic {
	
	Engine::Engine() = default;
	
	Engine::Engine(
		uint32_t errorMaximum,
		uint32_t warningMaximum
	) : errorMaximum( errorMaximum ),
		warningMaximum( warningMaximum ) {
	}
	
	void Engine::clear() {
		this->vdiagnostics.clear();
		this->errorCounts = 0;
		this->warningCounts = 0;
		this->sourceLines = nullptr;
	}
	
	void Engine::emit( Level level, const lookup::SourceSharedPointer& source, const std::string& messages, const std::string& hinting ) {
		this->vdiagnostics.emplace_back( level, source, messages, hinting );
		switch( level ) {
			case Level::Error:
			case Level::Fatal:
			case Level::ModuleNotFoundError:
			case Level::NameError:
				this->errorCounts++;
				break;
			case Level::Warning:
				this->warningCounts++;
				break;
			default:
				break;
		}
		if( this->printable ) {
			this->printDiagnostic( this->vdiagnostics.back() );
		}
		if( this->errorMaximum > 0 && this->errorCounts >= this->errorMaximum ) {
			throw DiagnosticLimitReachedError( "Diagnostic error limit reached" );
		}
	}
	
	void Engine::error( const lookup::SourceSharedPointer& source, const std::string& messages, const std::string& hinting ) {
		this->emit( Level::Error, source, messages, hinting );
	}
	
	void Engine::fatal( const lookup::SourceSharedPointer& source, const std::string& messages ) {
		this->emit( Level::Fatal, source, messages );
	}
	
	void Engine::note( const lookup::SourceSharedPointer& source, const std::string& messages ) {
		this->emit( Level::Note, source, messages );
	}
	
	void Engine::printAll() const {
		for( const diagnostic::Diagnostic& diagnostic : this->vdiagnostics ) {
			this->printDiagnostic( diagnostic );
		}
	}
	
	void Engine::printDiagnostic( const Diagnostic& diagnostic ) const {
		std::string message = diagnostic.messages;
		if( message.empty() ) {
			message = "<no message>";
		}
		std::string fileName = "<unknown>";
		uint32_t lineNumber = 0;
		uint32_t columnNumber = 0;
		if( diagnostic.source != nullptr ) {
			if( diagnostic.source->filename.empty() == false ) {
				fileName = diagnostic.source->filename;
			}
			if( diagnostic.source->location != nullptr ) {
				lineNumber = diagnostic.source->location->line;
				columnNumber = diagnostic.source->location->column;
			}
		}
		fmt::print( stderr, "{}: {}\n", toString( diagnostic.level ), message );
		fmt::print( stderr, "at {}:{}:{}\n", fileName, lineNumber, columnNumber );
		std::vector<std::string> fallbackLines;
		const std::vector<std::string>* sourceLinesPointer = this->sourceLines;
		if( ( sourceLinesPointer == nullptr || lineNumber == 0 || lineNumber > static_cast<uint32_t>( sourceLinesPointer->size() ) ) &&
			diagnostic.source != nullptr ) {
			std::vector<std::string> candidatePaths;
			if( diagnostic.source->filename.empty() == false ) {
				candidatePaths.push_back( diagnostic.source->filename );
			}
			if( diagnostic.source->pathname.empty() == false ) {
				candidatePaths.push_back( diagnostic.source->pathname );
				if( diagnostic.source->filename.empty() == false ) {
					candidatePaths.push_back( diagnostic.source->pathname + "/" + diagnostic.source->filename );
				}
			}
			for( const std::string& sourcePath : candidatePaths ) {
				std::ifstream sourceFile( sourcePath );
				if( sourceFile.is_open() == false ) {
					continue;
				}
				std::vector<std::string> readLines;
				std::string sourceLine;
				while( std::getline( sourceFile, sourceLine ) ) {
					readLines.push_back( sourceLine );
				}
				if( readLines.empty() == false ) {
					fallbackLines = std::move( readLines );
					sourceLinesPointer = &fallbackLines;
					break;
				}
			}
		}
		if( sourceLinesPointer == nullptr || lineNumber == 0 || lineNumber > static_cast<uint32_t>( sourceLinesPointer->size() ) ) {
			if( diagnostic.hinting.empty() == false ) {
				fmt::print( stderr, "  hint: {}\n", diagnostic.hinting );
			}
			return;
		}
		int errorLine = static_cast<int>( lineNumber );
		int totalLines = static_cast<int>( sourceLinesPointer->size() );
		int startLine = std::max( 1, errorLine - 4 );
		int endLine = std::min( totalLines, errorLine + 2 );
		while( startLine < errorLine ) {
			const std::string& startLineText = ( *sourceLinesPointer )[static_cast<size_t>( startLine - 1 )];
			std::string trimmedStartLine = startLineText;
			if( trimmedStartLine.empty() == false && trimmedStartLine.back() == '\r' ) {
				trimmedStartLine.pop_back();
			}
			if( trimmedStartLine.empty() == false ) {
				break;
			}
			startLine++;
		}
		while( endLine > errorLine ) {
			const std::string& endLineText = ( *sourceLinesPointer )[static_cast<size_t>( endLine - 1 )];
			std::string trimmedEndLine = endLineText;
			if( trimmedEndLine.empty() == false && trimmedEndLine.back() == '\r' ) {
				trimmedEndLine.pop_back();
			}
			if( trimmedEndLine.empty() == false ) {
				break;
			}
			endLine--;
		}
		int width = static_cast<int>( std::to_string( endLine ).size() );
		for( int currentLine = startLine; currentLine <= endLine; currentLine++ ) {
			const std::string& rawLine = ( *sourceLinesPointer )[static_cast<size_t>( currentLine - 1 )];
			std::string displayLine = rawLine;
			if( displayLine.empty() == false && displayLine.back() == '\r' ) {
				displayLine.pop_back();
			}
			bool isErrorLine = ( currentLine == errorLine );
			std::string marker = isErrorLine ? ">" : " ";
			fmt::print( stderr, "  {} {:>{}} | {}\n", marker, currentLine, width, displayLine );
			if( isErrorLine == false ) {
				continue;
			}
			int caretColumn = static_cast<int>( columnNumber );
			if( caretColumn < 1 ) {
				caretColumn = 1;
			}
			int lineLength = static_cast<int>( displayLine.size() );
			if( lineLength > 0 && caretColumn > lineLength ) {
				caretColumn = lineLength;
			}
			int caretLength = 1;
			if( diagnostic.source != nullptr && diagnostic.source->range != nullptr &&
				diagnostic.source->range->begin != nullptr && diagnostic.source->range->end != nullptr ) {
				uint32_t beginLine = diagnostic.source->range->begin->line;
				uint32_t beginColumn = diagnostic.source->range->begin->column;
				uint32_t endLineRange = diagnostic.source->range->end->line;
				uint32_t endColumnRange = diagnostic.source->range->end->column;
				if( beginLine == static_cast<uint32_t>( errorLine ) && beginColumn > 0 ) {
					caretColumn = static_cast<int>( beginColumn );
				}
				if( beginLine == static_cast<uint32_t>( errorLine ) && endLineRange == static_cast<uint32_t>( errorLine ) && endColumnRange >= beginColumn ) {
					caretLength = static_cast<int>( endColumnRange - beginColumn + 1 );
					if( caretLength < 1 ) {
						caretLength = 1;
					}
				}
			}
			if( lineLength > 0 && caretColumn > lineLength ) {
				caretColumn = lineLength;
			}
			int maxCaretLength = lineLength - caretColumn + 1;
			if( maxCaretLength < 1 ) {
				maxCaretLength = 1;
			}
			if( caretLength > maxCaretLength ) {
				caretLength = maxCaretLength;
			}
			int gutterWidth = 4 + width + 3;
			std::string padding( static_cast<size_t>( gutterWidth ), ' ' );
			for( int paddingIndex = 0; paddingIndex < caretColumn - 1 && paddingIndex < lineLength; paddingIndex++ ) {
				char sourceCharacter = displayLine[static_cast<size_t>( paddingIndex )];
				if( sourceCharacter == '\t' ) {
					padding.push_back( '\t' );
				}
				else {
					padding.push_back( ' ' );
				}
			}
			fmt::print( stderr, "{}{}\n", padding, std::string( static_cast<size_t>( caretLength ), '^' ) );
		}
		if( diagnostic.hinting.empty() == false ) {
			fmt::print( stderr, "  hint: {}\n", diagnostic.hinting );
		}
	}
	
	void Engine::warning( const lookup::SourceSharedPointer& source, const std::string& messages ) {
		this->emit( Level::Warning, source, messages );
	}
	
	fmt::color color( Level level ) {
		switch( level) {
			case Level::Note:
				return fmt::color::cyan;
			case Level::Error:
				return fmt::color::red;
			case Level::Fatal:
				return fmt::color::magenta;
			case Level::Warning:
				return fmt::color::yellow;
			default:
				return fmt::color::violet;
		}
	}
	
	std::string toString( Level level ) {
		switch( level) {
			case Level::Error:
				return "Error";
			case Level::Fatal:
				return "Fatal";
			case Level::ModuleNotFoundError:
				return "ModuleNotFoundError";
			case Level::NameError:
				return "NameError";
			case Level::Note:
				return "Note";
			case Level::Warning:
				return "Warning";
			default:
				return "Unspecified";
		}
	}
	
}
