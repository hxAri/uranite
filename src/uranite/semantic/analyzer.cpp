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

#include <unordered_set>

#include "uranite/common/enum-value.hpp"
#include "uranite/descriptor/descriptor.hpp"
#include "uranite/semantic/analyzer.hpp"

namespace uranite::semantic {
	
	/**
	 * @brief Looks up the compiler intrinsic backing a primitive wrapper method.
	 *
	 * The intrinsic registry is constructed lazily once and consulted for the
	 * concrete wrapper type and, when absent there, for each descriptor parent
	 * type in turn. This mirrors the dispatch performed by code generation so a
	 * `native` declaration can be validated against the intrinsics that will
	 * actually be emitted.
	 *
	 * @param typeName The short class name of the wrapper type (for example `I64`).
	 * @param methodName The short method name to resolve.
	 * @return A pointer to the matching intrinsic descriptor, or `nullptr` when none exists.
	 *
	 * Complexity:
	 * Time: O(n) over descriptor methods in the type's inheritance chain.
	 * Space: O(1)
	 */
	static const descriptor::BuiltinMethodDescriptor* lookupCompilerIntrinsic( const std::string& typeName, const std::string& methodName ) {
		static const descriptor::Builtin intrinsicRegistry;
		return intrinsicRegistry.lookupMethod( typeName, methodName );
	}

	// Defined later alongside the other type-registry introspection helpers, but
	// used by the declaration-collection routines above; declared here so the
	// translation unit compiles without relying on definition order.
	static std::string typeDeclarationSourceFile( const TypeSharedPointer& type );
	static bool scopeIsTypeOwnerScope( const ScopeSharedPointer& scope );
	bool substitutionMapIsSelfReferential( const std::unordered_map<std::string, TypeSharedPointer>& substitutionMap );
	static TypeSharedPointer findAdoptableSyntheticType(
		Registry& typeRegistry,
		Type::Kind expectedKind,
		const std::string& declarationName,
		const std::string& expectedQualified,
		const std::string& expectedPackage = std::string()
	);

	/**
	 * @brief Returns the AST declaration node pointer backing a declared type.
	 *
	 * Parameters:
	 * - type: Type instance whose backing declaration node is queried.
	 *
	 * Returns:
	 * Opaque pointer to the AST declaration node, or `nullptr` when the type is
	 * null or has no associated declaration node.
	 */
	static const void* typeDeclarationAstIdentity( const TypeSharedPointer& type ) {
		if( type == nullptr ) {
			return nullptr;
		}
		switch( type->kind ) {
			case Type::Kind::Class:
				return static_cast<const void*>( static_cast<ClassType*>( type.get() )->astDeclaration );
			case Type::Kind::Struct:
				return static_cast<const void*>( static_cast<StructType*>( type.get() )->astDeclaration );
			case Type::Kind::Enum:
				return static_cast<const void*>( static_cast<EnumType*>( type.get() )->astDeclaration );
			case Type::Kind::Interface:
				return static_cast<const void*>( static_cast<InterfaceType*>( type.get() )->astDeclaration );
			case Type::Kind::Trait:
				return static_cast<const void*>( static_cast<TraitType*>( type.get() )->astDeclaration );
			default:
				return nullptr;
		}
	}
	
	/**
	 * @brief Checks whether a registry candidate may denote the declaration being registered.
	 *
	 * Exact implemented rule:
	 *  - An empty @p expectedQualified means the caller has no qualified hint. Such call sites
	 *    already matched AST identity or declaring source file, and the declaration-less synthetic
	 *    fallback is disabled without a hint, so the name check is permissive here.
	 *  - Exact equality of two non-empty qualified names is always a match.
	 *  - A dotted candidate qualified name that is not exactly equal is a distinct declaration
	 *    (another package, or a different nesting such as `pkg.A.State` versus `pkg.B.State`).
	 *  - A bare candidate qualified name (no `.`) is the constructor default for a top-level
	 *    identity; nested declarations are only registered under dotted keys. It is rejected
	 *    against a nested expected name (the expected relative name still contains a dot after
	 *    removing the package prefix), which keeps a top-level `State` from colliding with
	 *    `Outer.State`. For a top-level expected name, package ownership is authoritative: a
	 *    package-owned bare candidate is rejected when the expected package is empty or differs.
	 *
	 * Parameters:
	 * - expectedQualified: Qualified name built for the declaration being analyzed.
	 * - expectedPackage: Package of the declaration being analyzed (empty for package-less files).
	 * - candidate: Registry candidate whose qualified name and package are tested.
	 *
	 * Returns:
	 * True when the candidate may belong to the declaration.
	 */
	static bool qualifiedIdentityCompatible(
		const std::string& expectedQualified,
		const std::string& expectedPackage,
		const TypeSharedPointer& candidate
	) {
		if( candidate == nullptr ) {
			return false;
		}
		const std::string& candidateQualified = candidate->qualified;
		const std::string& candidatePackage = candidate->package;
		if( expectedQualified.empty() ) {
			return true;
		}
		if( candidateQualified.empty() == false && candidateQualified == expectedQualified ) {
			return true;
		}
		std::string expectedRelativeName = expectedQualified;
		if( expectedPackage.empty() == false ) {
			const std::string packagePrefix = expectedPackage + ".";
			if( expectedRelativeName.rfind( packagePrefix, 0 ) == 0 ) {
				expectedRelativeName = expectedRelativeName.substr( packagePrefix.size() );
			}
		}
		const bool expectedIsNested = expectedRelativeName.find( '.' ) != std::string::npos;
		const bool candidateIsBare = candidateQualified.find( '.' ) == std::string::npos;
		if( candidateIsBare == false ) {
			return false;
		}
		if( expectedIsNested ) {
			return false;
		}
		if( candidatePackage.empty() == false && ( expectedPackage.empty() || candidatePackage != expectedPackage ) ) {
			return false;
		}
		return true;
	}
	
	/**
	 * @brief Reports whether a compound type already carries populated members.
	 *
	 * Used to prefer a fully populated duplicate over an empty/unqualified one when several
	 * registry entries describe the same declaration.
	 *
	 * Parameters:
	 * - candidate: Type instance to inspect.
	 *
	 * Returns:
	 * True when the type has at least one field, variant, method, or interface method.
	 */
	static bool compoundTypeIsPopulated( const TypeSharedPointer& candidate ) {
		if( candidate == nullptr ) {
			return false;
		}
		switch( candidate->kind ) {
			case Type::Kind::Class: {
				ClassType* classType = static_cast<ClassType*>( candidate.get() );
				return classType->fields.empty() == false || classType->methods.empty() == false;
			}
			case Type::Kind::Struct: {
				StructType* structType = static_cast<StructType*>( candidate.get() );
				return structType->fields.empty() == false || structType->methods.empty() == false;
			}
			case Type::Kind::Enum: {
				EnumType* enumType = static_cast<EnumType*>( candidate.get() );
				return enumType->variants.empty() == false || enumType->methods.empty() == false;
			}
			case Type::Kind::Interface: {
				InterfaceType* interfaceType = static_cast<InterfaceType*>( candidate.get() );
				return interfaceType->methods.empty() == false;
			}
			case Type::Kind::Trait: {
				TraitType* traitType = static_cast<TraitType*>( candidate.get() );
				return traitType->methods.empty() == false;
			}
			default: {
				return false;
			}
		}
	}
	
	/**
	 * @brief Orders two registry candidates for the same declaration deterministically.
	 *
	 * Preference order: non-empty qualified name, populated members, matching AST identity,
	 * then lexicographically smallest qualified/name and registry key. The final tie-break removes
	 * dependence on unordered-map iteration order. A package/scope-qualified name is stronger than 
	 * the constructor-default bare name.
	 *
	 * Parameters:
	 * - candidate: New candidate being considered.
	 * - candidateKey: Registry key under which the candidate was found.
	 * - current: Currently preferred candidate, or nullptr when none exists.
	 * - currentKey: Registry key of the current candidate.
	 * - declarationIdentity: Address of the declaration AST node being analyzed.
	 *
	 * Returns:
	 * True when `candidate` should replace `current` as the canonical instance.
	 */
	static bool canonicalCandidatePreferred( const TypeSharedPointer& candidate, const std::string& candidateKey, const TypeSharedPointer& current, const std::string& currentKey, const void* declarationIdentity ) {
		if( current == nullptr ) {
			return true;
		}
		auto qualifiedIdentityRank = []( const TypeSharedPointer& type ) -> int {
			if( type->qualified.empty() ) {
				return 0;
			}
			return type->qualified.find( '.' ) == std::string::npos ? 1 : 2;
		};
		int candidateQualifiedRank = qualifiedIdentityRank( candidate );
		int currentQualifiedRank = qualifiedIdentityRank( current );
		if( candidateQualifiedRank != currentQualifiedRank ) {
			return candidateQualifiedRank > currentQualifiedRank;
		}
		int candidatePopulatedRank = compoundTypeIsPopulated( candidate ) ? 1 : 0;
		int currentPopulatedRank = compoundTypeIsPopulated( current ) ? 1 : 0;
		if( candidatePopulatedRank != currentPopulatedRank ) {
			return candidatePopulatedRank > currentPopulatedRank;
		}
		int candidateIdentityRank = ( declarationIdentity != nullptr && typeDeclarationAstIdentity( candidate ) == declarationIdentity ) ? 1 : 0;
		int currentIdentityRank = ( declarationIdentity != nullptr && typeDeclarationAstIdentity( current ) == declarationIdentity ) ? 1 : 0;
		if( candidateIdentityRank != currentIdentityRank ) {
			return candidateIdentityRank > currentIdentityRank;
		}
		std::string candidateSortName = candidate->qualified.empty() ? candidate->name : candidate->qualified;
		std::string currentSortName = current->qualified.empty() ? current->name : current->qualified;
		if( candidateSortName != currentSortName ) {
			return candidateSortName < currentSortName;
		}
		return candidateKey < currentKey;
	}
	
	/**
	 * @brief Collects the registry type instances belonging to one declaration node.
	 *
	 * Different modules may declare types with the same short name (for example
	 * `TaskState` in both `uranite.os.task.task` and
	 * `uranite.concurrent.coroutine.task`). Because `Registry` indexes types under
	 * both short and qualified keys, `lookupType( name )` can return another
	 * module's type object and cause declaration analysis to populate that other
	 * type's fields, methods, or variants. This helper selects only registry
	 * entries registered for this declaration (matched by AST node identity, or
	 * by declaring source file when AST nodes were copied), rebinds those keys to
	 * one canonical instance, and lists that instance first. Generic instances
	 * are excluded because their type name differs from `declarationName`.
	 *
	 * Parameters:
	 * - typeRegistry: Type registry to inspect and unify keys in.
	 * - expectedKind: Expected `Type::Kind` of the declaration.
	 * - declarationName: Short name of the declaration.
	 * - declarationSource: Source span of the declaration for file fallback matching.
	 * - declarationIdentity: Address of the declaration AST node.
	 * - expectedQualified: Qualified name built for the declaration, used to reject same-file
	 *   candidates belonging to a different enclosing scope or package.
	 * - expectedPackage: Package of the declaration being collected.
	 *
	 * Returns:
	 * Matching type instances with the canonical instance first, or an empty
	 * vector when this declaration has no registered type instance yet.
	 */
	static std::vector<TypeSharedPointer> collectTypesForDeclaration(
		Registry& typeRegistry,
		Type::Kind expectedKind,
		const std::string& declarationName,
		const lookup::SourceSharedPointer& declarationSource,
		const void* declarationIdentity,
		const std::string& expectedQualified = std::string(),
		const std::string& expectedPackage = std::string()
	) {
		std::string declarationFilename;
		if( declarationSource != nullptr ) {
			declarationFilename = declarationSource->filename;
		}
		struct DeclarationMatch {
			TypeSharedPointer type;
			std::string key;
		};
		std::vector<DeclarationMatch> identityMatches;
		std::vector<DeclarationMatch> fileMatches;
		for( const std::pair<const std::string, TypeSharedPointer>& entry : typeRegistry.getUserTypes() ) {
			const TypeSharedPointer& candidate = entry.second;
			if( candidate == nullptr || candidate->kind != expectedKind || candidate->name != declarationName ) {
				continue;
			}
			const void* candidateIdentity = typeDeclarationAstIdentity( candidate );
			if( declarationIdentity != nullptr && candidateIdentity == declarationIdentity ) {
				identityMatches.push_back( DeclarationMatch{ candidate, entry.first } );
				continue;
			}
			if( declarationFilename.empty() || candidateIdentity == nullptr ) {
				continue;
			}
			if( typeDeclarationSourceFile( candidate ) != declarationFilename ) {
				continue;
			}
			if( qualifiedIdentityCompatible( expectedQualified, expectedPackage, candidate ) == false ) {
				continue;
			}
			fileMatches.push_back( DeclarationMatch{ candidate, entry.first } );
		}
		std::vector<DeclarationMatch> selectedMatches;
		if( identityMatches.empty() == false ) {
			selectedMatches = std::move( identityMatches );
		}
		else if( fileMatches.empty() == false ) {
			std::string anchorQualified;
			if( expectedQualified.empty() == false ) {
				for( const DeclarationMatch& fileMatch : fileMatches ) {
					if( fileMatch.type->qualified == expectedQualified ) {
						anchorQualified = expectedQualified;
						break;
					}
				}
			}
			if( anchorQualified.empty() ) {
				TypeSharedPointer anchorCandidate;
				std::string anchorKey;
				for( const DeclarationMatch& fileMatch : fileMatches ) {
					if( canonicalCandidatePreferred( fileMatch.type, fileMatch.key, anchorCandidate, anchorKey, declarationIdentity ) ) {
						anchorCandidate = fileMatch.type;
						anchorKey = fileMatch.key;
					}
				}
				if( anchorCandidate != nullptr ) {
					anchorQualified = anchorCandidate->qualified;
				}
			}
			for( const DeclarationMatch& fileMatch : fileMatches ) {
				if( anchorQualified.empty() || fileMatch.type->qualified.empty() || fileMatch.type->qualified == anchorQualified ) {
					selectedMatches.push_back( fileMatch );
				}
			}
		}
		if( selectedMatches.empty() ) {
			return std::vector<TypeSharedPointer>();
		}
		TypeSharedPointer canonical;
		std::string canonicalKey;
		for( const DeclarationMatch& selectedMatch : selectedMatches ) {
			if( canonicalCandidatePreferred( selectedMatch.type, selectedMatch.key, canonical, canonicalKey, declarationIdentity ) ) {
				canonical = selectedMatch.type;
				canonicalKey = selectedMatch.key;
			}
		}
		for( const DeclarationMatch& selectedMatch : selectedMatches ) {
			typeRegistry.registerType( selectedMatch.key, canonical );
		}
		if( canonical->qualified.empty() == false ) {
			typeRegistry.registerType( canonical->qualified, canonical );
		}
		std::vector<TypeSharedPointer> orderedMatches;
		orderedMatches.push_back( canonical );
		std::unordered_set<Type*> emittedIdentities;
		emittedIdentities.insert( canonical.get() );
		for( const DeclarationMatch& selectedMatch : selectedMatches ) {
			if( selectedMatch.type != canonical && emittedIdentities.insert( selectedMatch.type.get() ).second ) {
				orderedMatches.push_back( selectedMatch.type );
			}
		}
		return orderedMatches;
	}
	
	/**
	 * @brief Looks up the canonical type registered for a specific declaration AST node.
	 *
	 * Avoids resolving same-named types from unrelated modules through the global
	 * short-name registry slot. Falls back to `lookupType( declarationName )` only
	 * when no registry entry can be associated with the declaration.
	 *
	 * Parameters:
	 * - typeRegistry: Type registry to query.
	 * - expectedKind: Expected `Type::Kind` of the declaration.
	 * - declarationName: Short name of the declaration.
	 * - declarationSource: Source span of the declaration for file fallback matching.
	 * - declarationIdentity: Address of the declaration AST node.
	 *
	 * Returns:
	 * The canonical `TypeSharedPointer` for this declaration, or `nullptr` if absent.
	 */
	static TypeSharedPointer lookupTypeForDeclaration(
		Registry& typeRegistry,
		Type::Kind expectedKind,
		const std::string& declarationName,
		const lookup::SourceSharedPointer& declarationSource,
		const void* declarationIdentity,
		const std::string& expectedQualified = std::string(),
		const std::string& expectedPackage = std::string()
	) {
		std::vector<TypeSharedPointer> matches = collectTypesForDeclaration(
			typeRegistry, expectedKind, declarationName, declarationSource, declarationIdentity, expectedQualified, expectedPackage
		);
		if( matches.empty() == false ) {
			return matches.front();
		}
		// Analysis-pass call sites omit the qualified hint. By that point the registration pass
		// has attached AST identities, so collectTypesForDeclaration already finds the type; the
		// declaration-less fallback must stay disabled without a hint or a foreign placeholder
		// could leak through the global short-name slot.
		if( expectedQualified.empty() ) {
			return nullptr;
		}
		// Reuse only a declaration-less placeholder that genuinely belongs to this declaration
		// (same kind, short name, package, and qualified identity). A real type from another
		// module always carries its own AST identity and is never returned through this fallback.
		return findAdoptableSyntheticType( typeRegistry, expectedKind, declarationName, expectedQualified, expectedPackage );
	}
	
	/**
	 * @brief Finds a declaration-less placeholder that can be adopted by a real declaration.
	 *
	 * Forward/synthetic entries (including descriptor-provided placeholders) carry no AST node.
	 * They must be preserved when they describe the same kind, short name, and qualified identity
	 * as the declaration being registered; adopting them keeps existing shared-pointer references
	 * valid instead of overwriting the registry slot with a fresh object.
	 *
	 * Parameters:
	 * - typeRegistry: Registry to search.
	 * - expectedKind: Declaration type kind.
	 * - declarationName: Bare declaration name.
	 * - expectedQualified: Fully qualified name built for the declaration.
	 *
	 * Returns:
	 * The best matching placeholder, or nullptr when none exists.
	 */
	static TypeSharedPointer findAdoptableSyntheticType(
		Registry& typeRegistry,
		Type::Kind expectedKind,
		const std::string& declarationName,
		const std::string& expectedQualified,
		const std::string& expectedPackage
	) {
		TypeSharedPointer bestMatch;
		for( const std::pair<const std::string, TypeSharedPointer>& entry : typeRegistry.getUserTypes() ) {
			const TypeSharedPointer& candidate = entry.second;
			if( candidate == nullptr || candidate->kind != expectedKind || candidate->name != declarationName ) {
				continue;
			}
			if( typeDeclarationAstIdentity( candidate ) != nullptr ) {
				continue;
			}
			if( qualifiedIdentityCompatible( expectedQualified, expectedPackage, candidate ) == false ) {
				continue;
			}
			if( expectedPackage.empty() && candidate->package.empty() ) {
				continue;
			}
			if( bestMatch == nullptr ||
				( expectedQualified.empty() == false && candidate->qualified == expectedQualified && bestMatch->qualified != expectedQualified ) ) {
				bestMatch = candidate;
			}
		}
		return bestMatch;
	}
	
	static bool validateRegexLiteralPattern(
		const std::string& pattern,
		const std::string& flags,
		const lookup::SourceSharedPointer& source,
		diagnostic::Engine& diagnosticEngine
	) {
		bool unicodeMode = flags.find( 'u' ) != std::string::npos;
		size_t patternLength = pattern.size();
		size_t scanIndex = 0;
		int groupDepth = 0;
		int groupCount = 0;
		bool quantifiableAtom = false;
		bool previousWasQuantifier = false;
		std::unordered_set<std::string> namedGroups;
		std::vector<std::string> namedBackreferences;
		std::vector<int> numberedBackreferences;
		std::function<bool( const std::string&, size_t )> failValidation = [&]( const std::string& message, size_t offset ) -> bool {
			diagnosticEngine.error( source, fmt::format( "{} at pattern offset {}", message, offset ) );
			return false;
		};
		std::function<bool( char character )> isHexDigitCharacter = []( char character ) -> bool {
			return ( character >= '0' && character <= '9' ) || ( character >= 'a' && character <= 'f' ) || ( character >= 'A' && character <= 'F' );
		};
		std::function<bool( size_t, size_t )> bracedHexInRange = [&]( size_t digitsStart, size_t digitsEnd ) -> bool {
			long hexValue = 0;
			for( size_t hexIndex = digitsStart; hexIndex < digitsEnd; hexIndex++ ) {
				char hexCharacter = pattern[hexIndex];
				if( isHexDigitCharacter( hexCharacter ) == false ) {
					return false;
				}
				int hexDigit = 0;
				if( hexCharacter >= '0' && hexCharacter <= '9' ) {
					hexDigit = hexCharacter - '0';
				}
				else if( hexCharacter >= 'a' && hexCharacter <= 'f' ) {
					hexDigit = hexCharacter - 'a' + 10;
				}
				else {
					hexDigit = hexCharacter - 'A' + 10;
				}
				hexValue = hexValue * 16 + hexDigit;
				if( hexValue > 0x10FFFF ) {
					return false;
				}
			}
			return true;
		};
		std::function<bool( char character )> isNameStartCharacter = []( char character ) -> bool {
			return ( character >= 'a' && character <= 'z' ) || ( character >= 'A' && character <= 'Z' ) || character == '_';
		};
		std::function<bool( char character )> isNameCharacter = [&]( char character ) -> bool {
			return isNameStartCharacter( character ) || ( character >= '0' && character <= '9' );
		};
		while( scanIndex < patternLength ) {
			char currentCharacter = pattern[scanIndex];
			if( currentCharacter == '[' ) {
				size_t classStartOffset = scanIndex;
				scanIndex++;
				if( scanIndex < patternLength && pattern[scanIndex] == '^' ) {
					scanIndex++;
				}
				bool firstClassCharacter = true;
				bool closedClass = false;
				int previousClassCharacter = -1;
				while( scanIndex < patternLength ) {
					char classCharacter = pattern[scanIndex];
					if( classCharacter == '\\' ) {
						if( scanIndex + 1 >= patternLength ) {
							return failValidation( "trailing backslash in character class", scanIndex );
						}
						char escapedCharacter = pattern[scanIndex + 1];
						if( escapedCharacter == 'x' ) {
							if( scanIndex + 3 >= patternLength || isHexDigitCharacter( pattern[scanIndex + 2 ] ) == false || isHexDigitCharacter( pattern[scanIndex + 3 ] ) == false ) {
								return failValidation( "invalid \\x escape in character class", scanIndex );
							}
							scanIndex+= 4;
						}
						else if( escapedCharacter == 'u' ) {
							if( scanIndex + 5 >= patternLength || isHexDigitCharacter( pattern[scanIndex + 2 ] ) == false || isHexDigitCharacter( pattern[scanIndex + 3 ] ) == false || isHexDigitCharacter( pattern[scanIndex + 4 ] ) == false || isHexDigitCharacter( pattern[scanIndex + 5 ] ) == false ) {
								return failValidation( "invalid \\u escape in character class", scanIndex );
							}
							scanIndex+= 6;
						}
						else {
							scanIndex+= 2;
						}
						previousClassCharacter = -1;
						firstClassCharacter = false;
						continue;
					}
					if( classCharacter == ']' && firstClassCharacter == false ) {
						closedClass = true;
						scanIndex++;
						break;
					}
					if( classCharacter == '-' && previousClassCharacter >= 0 && scanIndex + 1 < patternLength && pattern[scanIndex + 1] != ']' ) {
						int rangeHighCharacter = static_cast<unsigned char>( pattern[scanIndex + 1] );
						if( rangeHighCharacter < previousClassCharacter ) {
							return failValidation( "invalid character class range", scanIndex );
						}
						previousClassCharacter = -1;
						firstClassCharacter = false;
						scanIndex++;
						continue;
					}
					previousClassCharacter = static_cast<unsigned char>( classCharacter );
					firstClassCharacter = false;
					scanIndex++;
				}
				if( closedClass == false ) {
					return failValidation( "unterminated character class", classStartOffset );
				}
				quantifiableAtom = true;
				previousWasQuantifier = false;
				continue;
			}
			if( currentCharacter == '(' ) {
				if( scanIndex + 1 < patternLength && pattern[scanIndex + 1] == '?' ) {
					if( scanIndex + 2 >= patternLength ) {
						return failValidation( "unterminated group extension", scanIndex );
					}
					char extensionCharacter = pattern[scanIndex + 2];
					if( extensionCharacter == ':' || extensionCharacter == '=' || extensionCharacter == '!' ) {
						groupDepth++;
						scanIndex+= 3;
						quantifiableAtom = false;
						previousWasQuantifier = false;
						continue;
					}
					if( extensionCharacter == '#' ) {
						size_t commentEnd = pattern.find( ')', scanIndex + 3 );
						if( commentEnd == std::string::npos ) {
							return failValidation( "unterminated comment group", scanIndex );
						}
						scanIndex = commentEnd + 1;
						quantifiableAtom = false;
						previousWasQuantifier = false;
						continue;
					}
					if( extensionCharacter == '<' ) {
						if( scanIndex + 3 < patternLength && ( pattern[scanIndex + 3] == '=' || pattern[scanIndex + 3] == '!' ) ) {
							groupDepth++;
							scanIndex+= 4;
							quantifiableAtom = false;
							previousWasQuantifier = false;
							continue;
						}
						size_t nameEnd = pattern.find( '>', scanIndex + 3 );
						if( nameEnd == std::string::npos ) {
							return failValidation( "unterminated named capture group", scanIndex );
						}
						std::string groupName = pattern.substr( scanIndex + 3, nameEnd - scanIndex - 3 );
						if( groupName.empty() || isNameStartCharacter( groupName[0] ) == false ) {
							return failValidation( "invalid capture group name", scanIndex );
						}
						for( char nameCharacter : groupName ) {
							if( isNameCharacter( nameCharacter ) == false ) {
								return failValidation( "invalid capture group name", scanIndex );
							}
						}
						if( namedGroups.count( groupName ) > 0 ) {
							return failValidation( fmt::format( "duplicate capture group name \"{}\"", groupName ), scanIndex );
						}
						namedGroups.insert( groupName );
						groupCount++;
						groupDepth++;
						scanIndex = nameEnd + 1;
						quantifiableAtom = false;
						previousWasQuantifier = false;
						continue;
					}
					size_t flagScanIndex = scanIndex + 2;
					bool seenMinus = false;
					bool seenFlagCharacter = false;
					while( flagScanIndex < patternLength && pattern[flagScanIndex] != ')' && pattern[flagScanIndex] != ':' ) {
						char flagCharacter = pattern[flagScanIndex];
						if( flagCharacter == '-' ) {
							if( seenMinus ) {
								return failValidation( "invalid inline modifier group", scanIndex );
							}
							seenMinus = true;
						}
						else if( flagCharacter == 'i' || flagCharacter == 'm' || flagCharacter == 's' || flagCharacter == 'x' || flagCharacter == 'u' ) {
							seenFlagCharacter = true;
						}
						else {
							return failValidation( "invalid inline modifier group", scanIndex );
						}
						flagScanIndex++;
					}
					if( flagScanIndex >= patternLength ) {
						return failValidation( "unterminated inline modifier group", scanIndex );
					}
					if( seenFlagCharacter == false && seenMinus == false ) {
						return failValidation( "invalid inline modifier group", scanIndex );
					}
					if( pattern[flagScanIndex] == ':' ) {
						groupDepth++;
					}
					scanIndex = flagScanIndex + 1;
					quantifiableAtom = false;
					previousWasQuantifier = false;
					continue;
				}
				groupCount++;
				groupDepth++;
				scanIndex++;
				quantifiableAtom = false;
				previousWasQuantifier = false;
				continue;
			}
			if( currentCharacter == ')' ) {
				if( groupDepth <= 0 ) {
					return failValidation( "unmatched closing parenthesis", scanIndex );
				}
				groupDepth--;
				scanIndex++;
				quantifiableAtom = true;
				previousWasQuantifier = false;
				continue;
			}
			if( currentCharacter == '|' ) {
				scanIndex++;
				quantifiableAtom = false;
				previousWasQuantifier = false;
				continue;
			}
			if( currentCharacter == '*' || currentCharacter == '+' || currentCharacter == '?' ) {
				if( quantifiableAtom == false ) {
					return failValidation( "quantifier without preceding atom", scanIndex );
				}
				if( previousWasQuantifier ) {
					return failValidation( "double quantifier", scanIndex );
				}
				scanIndex++;
				if( scanIndex < patternLength && ( pattern[scanIndex] == '?' || pattern[scanIndex] == '+' ) ) {
					scanIndex++;
				}
				previousWasQuantifier = true;
				continue;
			}
			if( currentCharacter == '{' ) {
				size_t closeBraceIndex = pattern.find( '}', scanIndex + 1 );
				bool looksLikeQuantifier = false;
				long quantifierMinimum = -1;
				long quantifierMaximum = -1;
				if( closeBraceIndex != std::string::npos && closeBraceIndex > scanIndex + 1 ) {
					std::string quantifierBody = pattern.substr( scanIndex + 1, closeBraceIndex - scanIndex - 1 );
					size_t commaPosition = quantifierBody.find( ',' );
					std::string minimumPart = commaPosition == std::string::npos ? quantifierBody : quantifierBody.substr( 0, commaPosition );
					std::string maximumPart = commaPosition == std::string::npos ? "" : quantifierBody.substr( commaPosition + 1 );
					bool minimumIsDigits = minimumPart.empty() == false;
					for( char digitCharacter : minimumPart ) {
						if( digitCharacter < '0' || digitCharacter > '9' ) {
							minimumIsDigits = false;
						}
					}
					bool maximumIsDigits = true;
					for( char digitCharacter : maximumPart ) {
						if( digitCharacter < '0' || digitCharacter > '9' ) {
							maximumIsDigits = false;
						}
					}
					if( minimumIsDigits && maximumIsDigits ) {
						looksLikeQuantifier = true;
						quantifierMinimum = std::stol( minimumPart );
						if( commaPosition == std::string::npos ) {
							quantifierMaximum = quantifierMinimum;
						}
						else if( maximumPart.empty() ) {
							quantifierMaximum = -1;
						}
						else {
							quantifierMaximum = std::stol( maximumPart );
						}
					}
				}
				if( looksLikeQuantifier ) {
					if( quantifiableAtom == false ) {
						return failValidation( "quantifier without preceding atom", scanIndex );
					}
					if( previousWasQuantifier ) {
						return failValidation( "double quantifier", scanIndex );
					}
					if( quantifierMaximum >= 0 && quantifierMaximum < quantifierMinimum ) {
						return failValidation( "quantifier range minimum exceeds maximum", scanIndex );
					}
					scanIndex = closeBraceIndex + 1;
					if( scanIndex < patternLength && ( pattern[scanIndex] == '?' || pattern[scanIndex] == '+' ) ) {
						scanIndex++;
					}
					previousWasQuantifier = true;
					continue;
				}
			}
			if( currentCharacter == '\\' ) {
				if( scanIndex + 1 >= patternLength ) {
					return failValidation( "trailing backslash", scanIndex );
				}
				char escapedCharacter = pattern[scanIndex + 1];
				if( escapedCharacter >= '1' && escapedCharacter <= '9' ) {
					size_t digitEndIndex = scanIndex + 1;
					int backreferenceNumber = 0;
					while( digitEndIndex < patternLength && pattern[digitEndIndex] >= '0' && pattern[digitEndIndex] <= '9' ) {
						backreferenceNumber = backreferenceNumber * 10 + ( pattern[digitEndIndex] - '0' );
						digitEndIndex++;
					}
					numberedBackreferences.push_back( backreferenceNumber );
					scanIndex = digitEndIndex;
					quantifiableAtom = true;
					previousWasQuantifier = false;
					continue;
				}
				if( escapedCharacter == 'k' ) {
					if( scanIndex + 2 >= patternLength || pattern[scanIndex + 2] != '<' ) {
						return failValidation( "invalid named backreference", scanIndex );
					}
					size_t nameEnd = pattern.find( '>', scanIndex + 3 );
					if( nameEnd == std::string::npos ) {
						return failValidation( "unterminated named backreference", scanIndex );
					}
					namedBackreferences.push_back( pattern.substr( scanIndex + 3, nameEnd - scanIndex - 3 ) );
					scanIndex = nameEnd + 1;
					quantifiableAtom = true;
					previousWasQuantifier = false;
					continue;
				}
				if( escapedCharacter == 'x' ) {
					if( scanIndex + 2 < patternLength && pattern[scanIndex + 2] == '{' ) {
						size_t braceEnd = pattern.find( '}', scanIndex + 3 );
						if( braceEnd == std::string::npos || braceEnd == scanIndex + 3 || bracedHexInRange( scanIndex + 3, braceEnd ) == false ) {
							return failValidation( "invalid \\x escape", scanIndex );
						}
						scanIndex = braceEnd + 1;
					}
					else {
						if( scanIndex + 3 >= patternLength || isHexDigitCharacter( pattern[scanIndex + 2] ) == false || isHexDigitCharacter( pattern[scanIndex + 3] ) == false ) {
							return failValidation( "invalid \\x escape", scanIndex );
						}
						scanIndex+= 4;
					}
					quantifiableAtom = true;
					previousWasQuantifier = false;
					continue;
				}
				if( escapedCharacter == 'u' ) {
					if( scanIndex + 2 < patternLength && pattern[scanIndex + 2] == '{' ) {
						size_t braceEnd = pattern.find( '}', scanIndex + 3 );
						if( braceEnd == std::string::npos || braceEnd == scanIndex + 3 || bracedHexInRange( scanIndex + 3, braceEnd ) == false ) {
							return failValidation( "invalid \\u escape", scanIndex );
						}
						scanIndex = braceEnd + 1;
					}
					else {
						if( scanIndex + 5 >= patternLength || isHexDigitCharacter( pattern[scanIndex + 2] ) == false || isHexDigitCharacter( pattern[scanIndex + 3] ) == false || isHexDigitCharacter( pattern[scanIndex + 4] ) == false || isHexDigitCharacter( pattern[scanIndex + 5] ) == false ) {
							return failValidation( "invalid \\u escape", scanIndex );
						}
						scanIndex+= 6;
					}
					quantifiableAtom = true;
					previousWasQuantifier = false;
					continue;
				}
				bool isAssertionEscape = escapedCharacter == 'b' || escapedCharacter == 'B' || escapedCharacter == 'A' || escapedCharacter == 'z' || escapedCharacter == 'Z';
				bool isShorthandEscape = escapedCharacter == 'd' || escapedCharacter == 'D' || escapedCharacter == 'w' || escapedCharacter == 'W' || escapedCharacter == 's' || escapedCharacter == 'S';
				bool isControlEscape = escapedCharacter == 'n' || escapedCharacter == 'r' || escapedCharacter == 't' || escapedCharacter == 'f' || escapedCharacter == 'v' || escapedCharacter == '0';
				bool isAlphaEscape = ( escapedCharacter >= 'a' && escapedCharacter <= 'z' ) || ( escapedCharacter >= 'A' && escapedCharacter <= 'Z' );
				if( unicodeMode && isAssertionEscape == false && isShorthandEscape == false && isControlEscape == false && isAlphaEscape ) {
					return failValidation( "invalid escape sequence in unicode mode", scanIndex );
				}
				scanIndex+= 2;
				quantifiableAtom = isAssertionEscape == false;
				previousWasQuantifier = false;
				continue;
			}
			if( currentCharacter == '^' || currentCharacter == '$' ) {
				scanIndex++;
				quantifiableAtom = false;
				previousWasQuantifier = false;
				continue;
			}
			scanIndex++;
			quantifiableAtom = true;
			previousWasQuantifier = false;
		}
		if( groupDepth != 0 ) {
			return failValidation( "unmatched opening parenthesis", patternLength );
		}
		for( int backreferenceNumber : numberedBackreferences ) {
			if( backreferenceNumber > groupCount ) {
				return failValidation( "backreference to undefined group", patternLength );
			}
		}
		for( const std::string& backreferenceName : namedBackreferences ) {
			if( namedGroups.count( backreferenceName ) == 0 ) {
				return failValidation( fmt::format( "backreference to undefined named group \"{}\"", backreferenceName ), patternLength );
			}
		}
		return true;
	}
	
	/**
	 * @brief Recursively checks if an expression or any of its sub-expressions contain a yield.
	 * 
	 * This function traverses the Abstract Syntax Tree (AST) to determine if a `YieldExpression`
	 * exists within the given expression tree. It handles nested structures such as
	 * binary operations and function call arguments.
	 * 
	 * @param expression A shared pointer to the AST node to be inspected.
	 * 
	 * @return true If a yield expression is found within the node or its children.
	 * @return false If no yield expression is found, or if the input expression is null.
	 * 
	 * @note This is a static helper function that performs a depth-first search (DFS)
	 *       on the expression tree.
	 */
	static bool containsYield( const ast::nodes::ExpressionSharedPointer& expression ) {
		if( expression == nullptr ) {
			return false;
		}
		if( expression->kind == ast::Node::Kind::YieldExpression ) {
			return true;
		}
		if( expression->kind == ast::Node::Kind::BinaryExpression ) {
			ast::nodes::BinaryExpression& binaryExpression = static_cast<ast::nodes::BinaryExpression&>( *expression );
			return containsYield( binaryExpression.left ) || containsYield( binaryExpression.right );
		}
		if( expression->kind == ast::Node::Kind::CallExpression ) {
			ast::nodes::CallExpression& callExpression = static_cast<ast::nodes::CallExpression&>( *expression );
			for( ast::nodes::ExpressionSharedPointer& argument : callExpression.arguments ) {
				if( containsYield( argument ) ) {
					return true;
				}
			}
		}
		return false;
	}
	
	/**
	 * @brief Recursively checks if a statement or any of its nested components contain a yield expression.
	 * 
	 * This function performs a deep traversal of a statement node. It checks for yields in:
	 * - Simple statements (Expressions, Returns, Variable initializers).
	 * - Control flow bodies (If, For, While blocks).
	 * 
	 * @param statement A shared pointer to the AST statement node to be inspected.
	 * 
	 * @return true If a yield is found within the statement or its nested blocks.
	 * @return false If no yield is found, or if the input statement is null.
	 * 
	 * @note This function complements @ref containsYield by handling statement-level
	 *       AST nodes and recursing into their constituent expression or statement bodies.
	 */
	static bool statementContainsYield( const ast::nodes::StatementSharedPointer& statement ) {
		if( statement != nullptr ) {
			if( statement->kind == ast::Node::Kind::ExpressionStatement ) {
				return containsYield( static_cast<ast::nodes::ExpressionStatement&>( *statement ).expression );
			}
			if( statement->kind == ast::Node::Kind::ForStatement ) {
				for( const ast::nodes::StatementSharedPointer& forBodyStatement : static_cast<ast::nodes::ForStatement&>( *statement ).body ) {
					if( statementContainsYield( forBodyStatement ) ) {
						return true;
					}
				}
			}
			if( statement->kind == ast::Node::Kind::IfStatement ) {
				ast::nodes::IfStatement& ifStatement = static_cast<ast::nodes::IfStatement&>( *statement );
				for( const ast::nodes::StatementSharedPointer& thenBodyStatement : ifStatement.thenBody ) {
					if( statementContainsYield( thenBodyStatement ) ) {
						return true;
					}
				}
				for( const ast::nodes::StatementSharedPointer& elseBodyStatement : ifStatement.elseBody ) {
					if( statementContainsYield( elseBodyStatement ) ) {
						return true;
					}
				}
			}
			if( statement->kind == ast::Node::Kind::ReturnStatement ) {
				return containsYield( static_cast<ast::nodes::ReturnStatement&>( *statement ).value );
			}
			if( statement->kind == ast::Node::Kind::VariableStatement ) {
				return containsYield( static_cast<ast::nodes::VariableStatement&>( *statement ).initializer );
			}
			if( statement->kind == ast::Node::Kind::WhileStatement ) {
				for( const ast::nodes::StatementSharedPointer& whileBodyStatement : static_cast<ast::nodes::WhileStatement&>( *statement ).body ) {
					if( statementContainsYield( whileBodyStatement ) ) {
						return true;
					}
				}
			}
		}
		return false;
	}
	
	static void collectGenericParamNamesFromType( const ast::nodes::TypeNodeSharedPointer& typeNode, const Registry& typeRegistry, std::vector<std::pair<std::string, lookup::SourceSharedPointer>>& results ) {
		if( typeNode == nullptr ) {
			return;
		}
		switch( typeNode->kind ) {
			case ast::Node::Kind::SimpleType: {
				ast::nodes::SimpleTypeNode& simpleNode = static_cast<ast::nodes::SimpleTypeNode&>( *typeNode );
				TypeSharedPointer resolved = typeRegistry.lookupType( simpleNode.name );
				if( resolved != nullptr && resolved->kind == Type::Kind::GenericParameter ) {
					results.emplace_back( simpleNode.name, typeNode->source );
				}
				break;
			}
			case ast::Node::Kind::GenericType: {
				ast::nodes::GenericTypeNode& genericNode = static_cast<ast::nodes::GenericTypeNode&>( *typeNode );
				for( ast::nodes::TypeNodeSharedPointer& argument : genericNode.typeArguments ) {
					collectGenericParamNamesFromType( argument, typeRegistry, results );
				}
				break;
			}
			case ast::Node::Kind::ArrayType: {
				ast::nodes::ArrayTypeNode& arrayNode = static_cast<ast::nodes::ArrayTypeNode&>( *typeNode );
				collectGenericParamNamesFromType( arrayNode.elementType, typeRegistry, results );
				break;
			}
			case ast::Node::Kind::OptionalType: {
				ast::nodes::OptionalTypeNode& optionalNode = static_cast<ast::nodes::OptionalTypeNode&>( *typeNode );
				collectGenericParamNamesFromType( optionalNode.innerType, typeRegistry, results );
				break;
			}
			case ast::Node::Kind::FunctionType: {
				ast::nodes::FunctionTypeNode& functionNode = static_cast<ast::nodes::FunctionTypeNode&>( *typeNode );
				for( ast::nodes::TypeNodeSharedPointer& paramType : functionNode.parameterTypes ) {
					collectGenericParamNamesFromType( paramType, typeRegistry, results );
				}
				collectGenericParamNamesFromType( functionNode.returnType, typeRegistry, results );
				break;
			}
			case ast::Node::Kind::TupleType: {
				ast::nodes::TupleTypeNode& tupleNode = static_cast<ast::nodes::TupleTypeNode&>( *typeNode );
				for( ast::nodes::TypeNodeSharedPointer& element : tupleNode.elements ) {
					collectGenericParamNamesFromType( element, typeRegistry, results );
				}
				break;
			}
			default:
				break;
		}
	}
	
	Analyzer::Analyzer( diagnostic::Engine& diagnostic ) : diagnostic( diagnostic ) {
		this->currentScope = std::make_shared<Scope>( Scope::Kind::Global );
		this->globalScope_ = this->currentScope;
		descriptor::Builtin builtinRegistry;
		builtinRegistry.populateSemaTypes( this->typeRegistry );
	}
	
	void Analyzer::setModuleImportScopes( const std::unordered_map<std::string, ModuleImportScope>& moduleImportScopes ) {
		this->moduleImportScopes_ = moduleImportScopes;
	}
	
	void Analyzer::importModuleTypes( const std::unordered_map<std::string, TypeSharedPointer>& types ) {
		for( const std::pair<const std::string, TypeSharedPointer>& entry : types ) {
			if( entry.second != nullptr && entry.second->name.empty() == false ) {
				this->registeredTypeShortNames_.insert( entry.second->name );
			}
			if( entry.second->kind == Type::Kind::Class ) {
				ClassTypeSharedPointer importedClass = std::static_pointer_cast<ClassType>( entry.second );
				if( importedClass->astDeclaration == nullptr ) {
					continue;
				}
				TypeSharedPointer existing = this->typeRegistry.lookupType( entry.first );
				if( existing != nullptr && existing->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer existingClass = std::static_pointer_cast<ClassType>( existing );
					if( existingClass->astDeclaration == nullptr ) {
						existingClass->astDeclaration = importedClass->astDeclaration;
						existingClass->fields = importedClass->fields;
						existingClass->methods = importedClass->methods;
						existingClass->baseClass = importedClass->baseClass;
						existingClass->interfaces = importedClass->interfaces;
						existingClass->genericParameters = importedClass->genericParameters;
						existingClass->typeSubstitutions = importedClass->typeSubstitutions;
						existingClass->virtualTable = importedClass->virtualTable;
						existingClass->objectSize = importedClass->objectSize;
						existingClass->alignment = importedClass->alignment;
					}
				}
				else {
					this->typeRegistry.registerType( entry.first, entry.second );
				}
				continue;
			}
			if( entry.second->kind == Type::Kind::Interface ) {
				InterfaceTypeSharedPointer importedInterface = std::static_pointer_cast<InterfaceType>( entry.second );
				if( importedInterface->astDeclaration == nullptr ) {
					continue;
				}
				TypeSharedPointer existing = this->typeRegistry.lookupType( entry.first );
				if( existing == nullptr ) {
					this->typeRegistry.registerType( entry.first, entry.second );
				}
				continue;
			}
			if( entry.second->kind == Type::Kind::Struct ) {
				StructTypeSharedPointer importedStruct = std::static_pointer_cast<StructType>( entry.second );
				if( importedStruct->astDeclaration == nullptr ) {
					continue;
				}
				TypeSharedPointer existing = this->typeRegistry.lookupType( entry.first );
				if( existing == nullptr ) {
					this->typeRegistry.registerType( entry.first, entry.second );
				}
				continue;
			}
			if( entry.second->kind == Type::Kind::Enum ) {
				EnumTypeSharedPointer importedEnum = std::static_pointer_cast<EnumType>( entry.second );
				if( importedEnum->astDeclaration == nullptr ) {
					continue;
				}
				TypeSharedPointer existing = this->typeRegistry.lookupType( entry.first );
				if( existing == nullptr ) {
					this->typeRegistry.registerType( entry.first, entry.second );
				}
				continue;
			}
			TypeSharedPointer existing = this->typeRegistry.lookupType( entry.first );
			if( existing == nullptr ) {
				this->typeRegistry.registerType( entry.first, entry.second );
			}
		}
	}
	
	void Analyzer::importModuleSymbols( const std::unordered_map<std::string, std::vector<SymbolSharedPointer>>& symbols ) {
		for( const std::pair<const std::string, std::vector<SymbolSharedPointer>>& entry : symbols ) {
			for( const SymbolSharedPointer& symbol : entry.second ) {
				this->currentScope->define( entry.first, symbol );
			}
		}
	}
	
	std::unordered_map<std::string, TypeSharedPointer> Analyzer::getRegisteredTypes() const {
		return this->typeRegistry.getUserTypes();
	}
	
	std::unordered_map<std::string, std::vector<SymbolSharedPointer>> Analyzer::getRegisteredSymbols() const {
		return this->globalScope_->symbols();
	}
	
	void Analyzer::preRegisterTypeStubs( ast::nodes::Program& program ) {
		if( program.module != nullptr ) {
			this->currentPackageName = program.module->name;
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration != nullptr ) {
				this->registerTypeDeclaration( declaration );
			}
		}
	}
	
	bool Analyzer::analyzeModuleRegistration( ast::nodes::Program& program ) {
		if( program.module != nullptr ) {
			this->currentPackageName = program.module->name;
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration != nullptr ) {
				this->registerTypeDeclaration( declaration );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr || declaration->kind != ast::Node::Kind::InterfaceDeclaration ) {
				continue;
			}
			ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
			InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
			if( interfaceType == nullptr || interfaceType->methods.empty() == false ) {
				continue;
			}
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : interfaceDeclaration.genericParameters ) {
				GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
				interfaceType->genericParameters.push_back( genericParameterType );
				this->typeRegistry.registerType( genericParameter->name, genericParameterType );
			}
			for( ast::nodes::DeclarationSharedPointer& method : interfaceDeclaration.methods ) {
				if( method->kind != ast::Node::Kind::FunctionDeclaration ) {
					continue;
				}
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
				std::vector<TypeSharedPointer> methodParameterTypes;
				std::vector<std::string> methodParameterNames;
				size_t methodRequiredParamCount = 0;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDeclaration.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterResolvedType = this->resolveType( parameter->type );
					methodParameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
					methodParameterNames.push_back( parameter->name );
					if( parameter->defaultValue == nullptr && parameter->isVariadic == false && parameter->isKeyword == false ) {
						methodRequiredParamCount++;
					}
				}
				TypeSharedPointer methodReturnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer methodFunctionType = this->typeRegistry.makeFunction( methodParameterTypes, methodReturnType );
				FunctionTypeSharedPointer methodFuncTypeCast = std::static_pointer_cast<FunctionType>( methodFunctionType );
				methodFuncTypeCast->parameterNames = std::move( methodParameterNames );
				methodFuncTypeCast->requiredParameterCount = methodRequiredParamCount;
				for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDeclaration.genericParameters ) {
					methodFuncTypeCast->genericParameterNames.push_back( genericParameter->name );
				}
				MethodInfo methodInformation;
				methodInformation.access = functionDeclaration.access;
				methodInformation.isFinal = false;
				methodInformation.isOverride = false;
				methodInformation.isProperty = functionDeclaration.isProperty;
				methodInformation.isStatic = functionDeclaration.isStatic;
				methodInformation.isVirtual = true;
				methodInformation.name = functionDeclaration.name;
				methodInformation.type = methodFunctionType;
				methodInformation.virtualTableIndex = -1;
				interfaceType->methods.push_back( methodInformation );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr || declaration->kind != ast::Node::Kind::InterfaceDeclaration ) {
				continue;
			}
			ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
			InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
			if( interfaceType == nullptr ) {
				continue;
			}
			this->pushScope( Scope::Kind::Class );
			for( ast::nodes::TypeNodeSharedPointer& parentInterfaceNode : interfaceDeclaration.parentInterfaces ) {
				TypeSharedPointer resolvedParentInterface = this->resolveType( parentInterfaceNode );
				if( resolvedParentInterface && resolvedParentInterface->kind == Type::Kind::Interface ) {
					interfaceType->parentInterfaces.push_back( resolvedParentInterface );
				}
			}
			this->popScope();
		}
		{
			bool hasChanges = true;
			int interfaceMethodPropagationIteration = 0;
			static constexpr int MAX_INTERFACE_PROPAGATION_ITERATIONS = 1000;
			while( hasChanges ) {
				if( interfaceMethodPropagationIteration++ >= MAX_INTERFACE_PROPAGATION_ITERATIONS ) {
					this->diagnostic.error( nullptr, "circular interface inheritance detected: method propagation did not converge" );
					break;
				}
				hasChanges = false;
				for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
					if( declaration == nullptr || declaration->kind != ast::Node::Kind::InterfaceDeclaration ) {
						continue;
					}
					ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
					InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
					if( interfaceType == nullptr ) {
						continue;
					}
					for( TypeSharedPointer& parentInterfaceType : interfaceType->parentInterfaces ) {
						if( parentInterfaceType == nullptr || parentInterfaceType->kind != Type::Kind::Interface ) {
							continue;
						}
						InterfaceTypeSharedPointer parentInterface = std::static_pointer_cast<InterfaceType>( parentInterfaceType );
						for( MethodInfo& parentMethod : parentInterface->methods ) {
							bool methodExists = false;
							for( MethodInfo& existingMethod : interfaceType->methods ) {
								if( existingMethod.name == parentMethod.name ) {
									methodExists = true;
									break;
								}
							}
							if( methodExists == false ) {
								interfaceType->methods.push_back( parentMethod );
								hasChanges = true;
							}
						}
					}
				}
			}
		}
		{
			bool methodOrderChanged = true;
			int methodOrderLimit = 100;
			while( methodOrderChanged && methodOrderLimit-- > 0 ) {
				methodOrderChanged = false;
				for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
					if( declaration == nullptr || declaration->kind != ast::Node::Kind::InterfaceDeclaration ) {
						continue;
					}
					ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
					InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
					if( interfaceType == nullptr ) {
						continue;
					}
					std::vector<std::string> orderedNames;
					std::set<std::string> addedNames;
					for( const TypeSharedPointer& parentType : interfaceType->parentInterfaces ) {
						if( parentType == nullptr || parentType->kind != Type::Kind::Interface ) {
							continue;
						}
						InterfaceType* parentInterface = static_cast<InterfaceType*>( parentType.get() );
						for( const std::string& methodName : parentInterface->methodOrder ) {
							if( addedNames.count( methodName ) == 0 ) {
								orderedNames.push_back( methodName );
								addedNames.insert( methodName );
							}
						}
					}
					for( const MethodInfo& method : interfaceType->methods ) {
						if( addedNames.count( method.name ) == 0 ) {
							orderedNames.push_back( method.name );
							addedNames.insert( method.name );
						}
					}
					if( orderedNames != interfaceType->methodOrder ) {
						std::vector<MethodInfo> reorderedMethods;
						for( const std::string& name : orderedNames ) {
							for( const MethodInfo& existingMethod : interfaceType->methods ) {
								if( existingMethod.name == name ) {
									reorderedMethods.push_back( existingMethod );
									break;
								}
							}
						}
						interfaceType->methods = reorderedMethods;
						interfaceType->methodOrder.clear();
						for( int methodIndex = 0; methodIndex < (int)interfaceType->methods.size(); methodIndex++ ) {
							interfaceType->methods[methodIndex].interfaceTableIndex = methodIndex;
							interfaceType->methodOrder.push_back( interfaceType->methods[methodIndex].name );
						}
						methodOrderChanged = true;
					}
				}
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr ) {
				continue;
			}
			if( declaration->kind == ast::Node::Kind::ClassDeclaration ) {
				ast::nodes::ClassDeclaration& classDeclaration = static_cast<ast::nodes::ClassDeclaration&>( *declaration );
				ClassTypeSharedPointer classType = std::dynamic_pointer_cast<ClassType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Class, classDeclaration.name, classDeclaration.source, &classDeclaration ) );
				if( classType != nullptr ) {
					this->populateClassMembers( classType );
				}
			}
			else if( declaration->kind == ast::Node::Kind::StructDeclaration ) {
				ast::nodes::StructDeclaration& structDeclaration = static_cast<ast::nodes::StructDeclaration&>( *declaration );
				StructTypeSharedPointer structType = std::dynamic_pointer_cast<StructType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Struct, structDeclaration.name, structDeclaration.source, &structDeclaration ) );
				if( structType != nullptr ) {
					this->populateStructFields( structType );
				}
			}
			else if( declaration->kind == ast::Node::Kind::EnumDeclaration ) {
				ast::nodes::EnumDeclaration& enumDeclaration = static_cast<ast::nodes::EnumDeclaration&>( *declaration );
				EnumTypeSharedPointer enumType = std::dynamic_pointer_cast<EnumType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Enum, enumDeclaration.name, enumDeclaration.source, &enumDeclaration ) );
				if( enumType != nullptr && enumType->variants.empty() ) {
					this->pushScope( Scope::Kind::Class );
					this->currentScope->classType = enumType;
					for( TypeSharedPointer& genericParameter : enumType->genericParameters ) {
						this->typeRegistry.registerType( genericParameter->name, genericParameter );
					}
					for( ast::nodes::TypeNodeSharedPointer& interfaceNode : enumDeclaration.interfaces ) {
						TypeSharedPointer resolvedInterface = this->resolveType( interfaceNode );
						if( resolvedInterface && resolvedInterface->kind == Type::Kind::Interface ) {
							enumType->interfaces.push_back( resolvedInterface );
						}
					}
				for( TypeSharedPointer& genericParameter : enumType->genericParameters ) {
					this->typeRegistry.unregisterType( genericParameter->name );
				}
					int64_t moduleEnumDiscriminant = 0;
					for( ast::nodes::EnumVariantSharedPointer& variant : enumDeclaration.variants ) {
						EnumVariantInfo variantInfo;
						variantInfo.name = variant->name;
						int64_t moduleExplicitValue = 0;
						if( variant->backedValue != nullptr && common::evaluateEnumBackedValue( variant->backedValue, moduleExplicitValue ) ) {
							variantInfo.discriminant = moduleExplicitValue;
						}
						else {
							variantInfo.discriminant = moduleEnumDiscriminant;
						}
						moduleEnumDiscriminant = variantInfo.discriminant + 1;
						enumType->variants.push_back( variantInfo );
					}
					this->popScope();
				}
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr ) {
				continue;
			}
			if( declaration->kind == ast::Node::Kind::ExternDeclaration ) {
				ast::nodes::ExternDeclaration& externDeclaration = static_cast<ast::nodes::ExternDeclaration&>( *declaration );
				std::vector<TypeSharedPointer> parameterTypes;
				std::vector<std::string> parameterNames;
				for( ast::nodes::ExternParameter& parameter : externDeclaration.parameters ) {
					TypeSharedPointer parameterResolvedType = this->resolveType( parameter.type );
					parameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
					parameterNames.push_back( parameter.name );
				}
				TypeSharedPointer returnType = externDeclaration.returnType ? this->resolveType( externDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer functionType = this->typeRegistry.makeFunction( parameterTypes, returnType, externDeclaration.isVariadic );
				std::static_pointer_cast<FunctionType>( functionType )->isExtern = true;
				std::static_pointer_cast<FunctionType>( functionType )->parameterNames = std::move( parameterNames );
				SymbolSharedPointer functionSymbol = std::make_shared<Symbol>( externDeclaration.name, Symbol::Kind::Function, externDeclaration.source, functionType );
				functionSymbol->access = externDeclaration.access;
				functionSymbol->isInitialized = true;
				functionSymbol->sourceModule = this->currentPackageName;
				this->currentScope->define( externDeclaration.name, functionSymbol );
			}
			else if( declaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *declaration );
				std::unordered_set<std::string> savedFuncGenericParams = this->currentGenericParameterNames;
				std::vector<std::pair<std::string, TypeSharedPointer>> savedFuncGenericTypes;
				for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDeclaration.genericParameters ) {
					TypeSharedPointer existing = this->typeRegistry.lookupType( genericParameter->name );
					savedFuncGenericTypes.emplace_back( genericParameter->name, existing );
					GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
					this->typeRegistry.registerType( genericParameter->name, genericParameterType );
					this->currentGenericParameterNames.insert( genericParameter->name );
				}
				std::vector<TypeSharedPointer> parameterTypes;
				std::vector<std::string> parameterNames;
				int regVariadicIdx = -1;
				int regKeywordIdx = -1;
				bool regSeenVariadic = false;
				TypeSharedPointer regVariadicElemType;
				TypeSharedPointer regKwargValType;
				std::vector<std::string> regKwOnlyNames;
				std::vector<TypeSharedPointer> regKwOnlyTypes;
				int regParamIdx = 0;
				size_t regRequiredParamCount = 0;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDeclaration.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterResolvedType = this->resolveType( parameter->type );
					if( parameter->isVariadic ) {
						regSeenVariadic = true;
						TypeSharedPointer elementType = parameterResolvedType;
						if( parameterResolvedType && parameterResolvedType->kind == Type::Kind::Array ) {
							elementType = std::static_pointer_cast<ArrayType>( parameterResolvedType )->elementType;
						}
						regVariadicElemType = elementType ? elementType : this->typeRegistry.getError();
						regVariadicIdx = regParamIdx;
						parameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::args::Name, { regVariadicElemType }, parameter->source ) );
					}
					else if( parameter->isKeyword ) {
						regKwargValType = parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError();
						regKeywordIdx = regParamIdx;
						parameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::kwargs::Name, { regKwargValType }, parameter->source ) );
					}
					else {
						parameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
						if( regSeenVariadic && parameter->defaultValue ) {
							regKwOnlyNames.push_back( parameter->name );
							regKwOnlyTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
						}
						if( parameter->defaultValue == nullptr ) {
							regRequiredParamCount++;
						}
					}
					parameterNames.push_back( parameter->name );
					regParamIdx++;
				}
				TypeSharedPointer returnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer functionType = this->typeRegistry.makeFunction( parameterTypes, returnType );
				FunctionTypeSharedPointer concreteFuncType = std::static_pointer_cast<FunctionType>( functionType );
				concreteFuncType->parameterNames = std::move( parameterNames );
				concreteFuncType->requiredParameterCount = regRequiredParamCount;
				concreteFuncType->variadicParameterIndex = regVariadicIdx;
				concreteFuncType->keywordParameterIndex = regKeywordIdx;
				concreteFuncType->variadicElementType = regVariadicElemType;
				concreteFuncType->keywordValueType = regKwargValType;
				concreteFuncType->keywordOnlyParamNames = std::move( regKwOnlyNames );
				concreteFuncType->keywordOnlyParamTypes = std::move( regKwOnlyTypes );
				for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDeclaration.genericParameters ) {
					concreteFuncType->genericParameterNames.push_back( genericParameter->name );
				}
				SymbolSharedPointer functionSymbol = std::make_shared<Symbol>( functionDeclaration.name, Symbol::Kind::Function, functionDeclaration.source, functionType );
				functionSymbol->access = functionDeclaration.access;
				functionSymbol->isInitialized = true;
				functionSymbol->sourceModule = this->currentPackageName;
				this->currentScope->define( functionDeclaration.name, functionSymbol );
				for( std::pair<std::string, TypeSharedPointer>& saved : savedFuncGenericTypes ) {
					if( saved.second != nullptr ) {
						this->typeRegistry.registerType( saved.first, saved.second );
					}
					else {
						this->typeRegistry.unregisterType( saved.first );
					}
				}
				this->currentGenericParameterNames = savedFuncGenericParams;
			}
			else if( declaration->kind == ast::Node::Kind::ConstantDeclaration ) {
				ast::nodes::ConstantDeclaration& constDeclaration = static_cast<ast::nodes::ConstantDeclaration&>( *declaration );
				TypeSharedPointer constResolvedType = constDeclaration.type ? this->resolveType( constDeclaration.type ) : nullptr;
				if( constResolvedType ) {
					SymbolSharedPointer constSymbol = std::make_shared<Symbol>( constDeclaration.name, Symbol::Kind::Variable, constDeclaration.source, constResolvedType );
					constSymbol->access = constDeclaration.access;
					constSymbol->isInitialized = true;
					if( constDeclaration.isGlobalVariable ) {
						constSymbol->isMutable = true;
					}
					this->currentScope->define( constDeclaration.name, constSymbol );
				}
			}
		}
		return this->diagnostic.hasErrors() == false;
	}
	
	bool Analyzer::analyze( ast::nodes::Program& program ) {
		if( program.module != nullptr ) {
			this->currentPackageName = program.module->name;
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration != nullptr ) {
				this->registerTypeDeclaration( declaration );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr || declaration->kind != ast::Node::Kind::InterfaceDeclaration ) {
				continue;
			}
			ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
			InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
			if( interfaceType == nullptr || interfaceType->methods.empty() == false ) {
				continue;
			}
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : interfaceDeclaration.genericParameters ) {
				GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
				interfaceType->genericParameters.push_back( genericParameterType );
				this->typeRegistry.registerType( genericParameter->name, genericParameterType );
			}
			for( ast::nodes::DeclarationSharedPointer& method : interfaceDeclaration.methods ) {
				if( method->kind != ast::Node::Kind::FunctionDeclaration ) {
					continue;
				}
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
				std::vector<TypeSharedPointer> methodParameterTypes;
				std::vector<std::string> methodParameterNames;
				size_t methodRequiredParamCount = 0;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDeclaration.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterResolvedType = this->resolveType( parameter->type );
					methodParameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
					methodParameterNames.push_back( parameter->name );
					if( parameter->defaultValue == nullptr && parameter->isVariadic == false && parameter->isKeyword == false ) {
						methodRequiredParamCount++;
					}
				}
				TypeSharedPointer methodReturnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer methodFunctionType = this->typeRegistry.makeFunction( methodParameterTypes, methodReturnType );
				FunctionTypeSharedPointer methodFuncTypeCast = std::static_pointer_cast<FunctionType>( methodFunctionType );
				methodFuncTypeCast->parameterNames = std::move( methodParameterNames );
				methodFuncTypeCast->requiredParameterCount = methodRequiredParamCount;
				for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDeclaration.genericParameters ) {
					methodFuncTypeCast->genericParameterNames.push_back( genericParameter->name );
				}
				MethodInfo methodInformation;
				methodInformation.access = functionDeclaration.access;
				methodInformation.isFinal = false;
				methodInformation.isOverride = false;
				methodInformation.isProperty = functionDeclaration.isProperty;
				methodInformation.isStatic = functionDeclaration.isStatic;
				methodInformation.isVirtual = true;
				methodInformation.name = functionDeclaration.name;
				methodInformation.type = methodFunctionType;
				methodInformation.virtualTableIndex = -1;
				interfaceType->methods.push_back( methodInformation );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr ) {
				continue;
			}
			if( declaration->kind == ast::Node::Kind::ClassDeclaration ) {
				ast::nodes::ClassDeclaration& classDeclaration = static_cast<ast::nodes::ClassDeclaration&>( *declaration );
				ClassTypeSharedPointer classType = std::dynamic_pointer_cast<ClassType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Class, classDeclaration.name, classDeclaration.source, &classDeclaration ) );
				if( classType == nullptr ) {
					continue;
				}
				this->pushScope( Scope::Kind::Class );
				for( TypeSharedPointer& genericParameter : classType->genericParameters ) {
					this->typeRegistry.registerType( genericParameter->name, genericParameter );
				}
				for( ast::nodes::TypeNodeSharedPointer& interfaceNode : classDeclaration.interfaces ) {
					TypeSharedPointer resolvedInterface = this->resolveType( interfaceNode );
					if( resolvedInterface && resolvedInterface->kind == Type::Kind::Interface ) {
						classType->interfaces.push_back( resolvedInterface );
					}
				}
				for( TypeSharedPointer& genericParameter : classType->genericParameters ) {
					this->typeRegistry.unregisterType( genericParameter->name );
				}
				this->popScope();
			}
			else if( declaration->kind == ast::Node::Kind::EnumDeclaration ) {
				ast::nodes::EnumDeclaration& enumDeclaration = static_cast<ast::nodes::EnumDeclaration&>( *declaration );
				EnumTypeSharedPointer enumType = std::dynamic_pointer_cast<EnumType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Enum, enumDeclaration.name, enumDeclaration.source, &enumDeclaration ) );
				if( enumType == nullptr ) {
					continue;
				}
				this->pushScope( Scope::Kind::Class );
				this->currentScope->classType = enumType;
				for( TypeSharedPointer& genericParameter : enumType->genericParameters ) {
					this->typeRegistry.registerType( genericParameter->name, genericParameter );
				}
				for( ast::nodes::TypeNodeSharedPointer& interfaceNode : enumDeclaration.interfaces ) {
					TypeSharedPointer resolvedInterface = this->resolveType( interfaceNode );
					if( resolvedInterface && resolvedInterface->kind == Type::Kind::Interface ) {
						enumType->interfaces.push_back( resolvedInterface );
					}
				}
				this->popScope();
			}
			else if( declaration->kind == ast::Node::Kind::InterfaceDeclaration ) {
				ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
				InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
				if( interfaceType == nullptr ) {
					continue;
				}
				this->pushScope( Scope::Kind::Class );
				for( ast::nodes::GenericParameterSharedPointer& genericParameter : interfaceDeclaration.genericParameters ) {
					GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
					interfaceType->genericParameters.push_back( genericParameterType );
					this->typeRegistry.registerType( genericParameter->name, genericParameterType );
				}
				for( ast::nodes::TypeNodeSharedPointer& parentInterfaceNode : interfaceDeclaration.parentInterfaces ) {
					TypeSharedPointer resolvedParentInterface = this->resolveType( parentInterfaceNode );
					if( resolvedParentInterface && resolvedParentInterface->kind == Type::Kind::Interface ) {
						interfaceType->parentInterfaces.push_back( resolvedParentInterface );
					}
				}
				this->popScope();
			}
		}
		{
			bool hasChanges = true;
			int interfaceMethodPropagationIteration = 0;
			static constexpr int MAX_INTERFACE_PROPAGATION_ITERATIONS = 1000;
			while( hasChanges ) {
				if( interfaceMethodPropagationIteration++ >= MAX_INTERFACE_PROPAGATION_ITERATIONS ) {
					this->diagnostic.error( nullptr, "circular interface inheritance detected: method propagation did not converge" );
					break;
				}
				hasChanges = false;
				for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
					if( declaration == nullptr || declaration->kind != ast::Node::Kind::InterfaceDeclaration ) {
						continue;
					}
					ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
					InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
					if( interfaceType == nullptr ) {
						continue;
					}
					for( TypeSharedPointer& parentInterfaceType : interfaceType->parentInterfaces ) {
						if( parentInterfaceType == nullptr || parentInterfaceType->kind != Type::Kind::Interface ) {
							continue;
						}
						InterfaceTypeSharedPointer parentInterface = std::static_pointer_cast<InterfaceType>( parentInterfaceType );
						for( MethodInfo& parentMethod : parentInterface->methods ) {
							bool methodExists = false;
							for( MethodInfo& existingMethod : interfaceType->methods ) {
								if( existingMethod.name == parentMethod.name ) {
									methodExists = true;
									break;
								}
							}
							if( methodExists == false ) {
								interfaceType->methods.push_back( parentMethod );
								hasChanges = true;
							}
						}
					}
				}
			}
		}
		{
			bool methodOrderChanged = true;
			int methodOrderLimit = 100;
			while( methodOrderChanged && methodOrderLimit-- > 0 ) {
				methodOrderChanged = false;
				for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
					if( declaration == nullptr || declaration->kind != ast::Node::Kind::InterfaceDeclaration ) {
						continue;
					}
					ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
					InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration ) );
					if( interfaceType == nullptr ) {
						continue;
					}
					std::vector<std::string> orderedNames;
					std::set<std::string> addedNames;
					for( const TypeSharedPointer& parentType : interfaceType->parentInterfaces ) {
						if( parentType == nullptr || parentType->kind != Type::Kind::Interface ) {
							continue;
						}
						InterfaceType* parentInterface = static_cast<InterfaceType*>( parentType.get() );
						for( const std::string& methodName : parentInterface->methodOrder ) {
							if( addedNames.count( methodName ) == 0 ) {
								orderedNames.push_back( methodName );
								addedNames.insert( methodName );
							}
						}
					}
					for( const MethodInfo& method : interfaceType->methods ) {
						if( addedNames.count( method.name ) == 0 ) {
							orderedNames.push_back( method.name );
							addedNames.insert( method.name );
						}
					}
					if( orderedNames != interfaceType->methodOrder ) {
						std::vector<MethodInfo> reorderedMethods;
						for( const std::string& name : orderedNames ) {
							for( const MethodInfo& existingMethod : interfaceType->methods ) {
								if( existingMethod.name == name ) {
									reorderedMethods.push_back( existingMethod );
									break;
								}
							}
						}
						interfaceType->methods = reorderedMethods;
						interfaceType->methodOrder.clear();
						for( int methodIndex = 0; methodIndex < (int)interfaceType->methods.size(); methodIndex++ ) {
							interfaceType->methods[methodIndex].interfaceTableIndex = methodIndex;
							interfaceType->methodOrder.push_back( interfaceType->methods[methodIndex].name );
						}
						methodOrderChanged = true;
					}
				}
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr ) {
				continue;
			}
			switch( declaration->kind ) {
				case ast::Node::Kind::ClassDeclaration:
				case ast::Node::Kind::EnumDeclaration:
				case ast::Node::Kind::InterfaceDeclaration:
				case ast::Node::Kind::StructDeclaration:
					break;
				case ast::Node::Kind::ExternDeclaration: {
					ast::nodes::ExternDeclaration& externDeclaration = static_cast<ast::nodes::ExternDeclaration&>( *declaration );
					std::vector<TypeSharedPointer> parameterTypes;
					std::vector<std::string> parameterNames;
					for( ast::nodes::ExternParameter& parameter : externDeclaration.parameters ) {
						TypeSharedPointer parameterResolvedType = this->resolveType( parameter.type );
						parameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
						parameterNames.push_back( parameter.name );
					}
					TypeSharedPointer returnType = externDeclaration.returnType ? this->resolveType( externDeclaration.returnType ) : this->typeRegistry.getVoid();
					TypeSharedPointer functionType = this->typeRegistry.makeFunction( parameterTypes, returnType, externDeclaration.isVariadic );
					std::static_pointer_cast<FunctionType>( functionType )->isExtern = true;
					std::static_pointer_cast<FunctionType>( functionType )->parameterNames = std::move( parameterNames );
					SymbolSharedPointer functionSymbol = std::make_shared<Symbol>( externDeclaration.name, Symbol::Kind::Function, externDeclaration.source, functionType );
					functionSymbol->access = externDeclaration.access;
					functionSymbol->isInitialized = true;
					functionSymbol->sourceModule = this->currentPackageName;
					this->currentScope->define( externDeclaration.name, functionSymbol );
					break;
				}
				case ast::Node::Kind::FunctionDeclaration: {
					ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *declaration );
					std::unordered_set<std::string> savedPreRegFuncGenericParams = this->currentGenericParameterNames;
					std::vector<std::pair<std::string, TypeSharedPointer>> savedPreRegGenericTypes;
					for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDeclaration.genericParameters ) {
						TypeSharedPointer existing = this->typeRegistry.lookupType( genericParameter->name );
						savedPreRegGenericTypes.emplace_back( genericParameter->name, existing );
						GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
						this->typeRegistry.registerType( genericParameter->name, genericParameterType );
						this->currentGenericParameterNames.insert( genericParameter->name );
					}
					for( ast::nodes::StatementSharedPointer& bodyStatement : functionDeclaration.body ) {
						if( statementContainsYield( bodyStatement ) ) {
							functionDeclaration.isGenerator = true;
							break;
						}
					}
					std::vector<TypeSharedPointer> parameterTypes;
					std::vector<std::string> parameterNames;
					int preRegVariadicIdx = -1;
					int preRegKeywordIdx = -1;
					bool preRegSeenVariadic = false;
					TypeSharedPointer preRegVariadicElemType;
					TypeSharedPointer preRegKwargValType;
					std::vector<std::string> preRegKwOnlyNames;
					std::vector<TypeSharedPointer> preRegKwOnlyTypes;
					int preRegParamIdx = 0;
					size_t preRegRequiredParamCount = 0;
					for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDeclaration.parameters ) {
						if( parameter->isSelf ) {
							continue;
						}
						TypeSharedPointer parameterResolvedType = this->resolveType( parameter->type );
						if( parameter->isVariadic ) {
							preRegSeenVariadic = true;
							TypeSharedPointer elementType = parameterResolvedType;
							if( parameterResolvedType && parameterResolvedType->kind == Type::Kind::Array ) {
								elementType = std::static_pointer_cast<ArrayType>( parameterResolvedType )->elementType;
							}
							preRegVariadicElemType = elementType ? elementType : this->typeRegistry.getError();
							preRegVariadicIdx = preRegParamIdx;
							parameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::args::Name, { preRegVariadicElemType }, parameter->source ) );
						}
						else if( parameter->isKeyword ) {
							preRegKwargValType = parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError();
							preRegKeywordIdx = preRegParamIdx;
							parameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::kwargs::Name, { preRegKwargValType }, parameter->source ) );
						}
						else {
							parameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
							if( preRegSeenVariadic && parameter->defaultValue ) {
								preRegKwOnlyNames.push_back( parameter->name );
								preRegKwOnlyTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
							}
							if( parameter->defaultValue == nullptr ) {
								preRegRequiredParamCount++;
							}
						}
						parameterNames.push_back( parameter->name );
						preRegParamIdx++;
					}
					TypeSharedPointer returnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
					if( returnType && returnType->kind == Type::Kind::Generator ) {
						functionDeclaration.isGenerator = true;
					}
					if( functionDeclaration.isAsync && returnType->kind != Type::Kind::Future ) {
						std::string asyncErrorMessage = fmt::format( "async function \"{}\" must declare return type as \"Future<T>\"", functionDeclaration.name );
						this->diagnostic.error( functionDeclaration.source, asyncErrorMessage );
					}
					if( functionDeclaration.isGenerator && returnType->kind != Type::Kind::Generator ) {
						returnType = this->typeRegistry.makeGenerator( returnType );
					}
					TypeSharedPointer functionType = this->typeRegistry.makeFunction( parameterTypes, returnType );
					FunctionTypeSharedPointer concreteFuncType = std::static_pointer_cast<FunctionType>( functionType );
					concreteFuncType->parameterNames = std::move( parameterNames );
					concreteFuncType->requiredParameterCount = preRegRequiredParamCount;
					concreteFuncType->variadicParameterIndex = preRegVariadicIdx;
					concreteFuncType->keywordParameterIndex = preRegKeywordIdx;
					concreteFuncType->variadicElementType = preRegVariadicElemType;
					concreteFuncType->keywordValueType = preRegKwargValType;
					concreteFuncType->keywordOnlyParamNames = std::move( preRegKwOnlyNames );
					concreteFuncType->keywordOnlyParamTypes = std::move( preRegKwOnlyTypes );
					for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDeclaration.genericParameters ) {
						concreteFuncType->genericParameterNames.push_back( genericParameter->name );
					}
					if( functionDeclaration.raisesTypes.empty() == false ) {
						for( ast::nodes::TypeNodeSharedPointer& raiseTypeNode : functionDeclaration.raisesTypes ) {
							TypeSharedPointer resolvedException = this->resolveType( raiseTypeNode );
							if( resolvedException ) {
								concreteFuncType->exceptionTypes.push_back( resolvedException );
							}
						}
					}
					SymbolSharedPointer functionSymbol = std::make_shared<Symbol>( functionDeclaration.name, Symbol::Kind::Function, functionDeclaration.source, functionType );
					functionSymbol->access = functionDeclaration.access;
					functionSymbol->isInitialized = true;
					functionSymbol->sourceModule = this->currentPackageName;
					if( this->currentScope->define( functionDeclaration.name, functionSymbol ) == false ) {
						std::string duplicateOverloadMessage = fmt::format( "function \"{}\" already has an overload with the same parameter signature", functionDeclaration.name );
						this->diagnostic.error( functionDeclaration.source, duplicateOverloadMessage );
					}
					for( const std::pair<std::string, TypeSharedPointer>& saved : savedPreRegGenericTypes ) {
						if( saved.second != nullptr ) {
							this->typeRegistry.registerType( saved.first, saved.second );
						}
						else {
							this->typeRegistry.unregisterType( saved.first );
						}
					}
					this->currentGenericParameterNames = savedPreRegFuncGenericParams;
					break;
				}
				case ast::Node::Kind::TypeAliasDeclaration: {
					ast::nodes::TypeAliasDeclaration& aliasDeclaration = static_cast<ast::nodes::TypeAliasDeclaration&>( *declaration );
					TypeSharedPointer resolvedAliasType = this->resolveType( aliasDeclaration.aliasedTypeNode );
					if( resolvedAliasType ) {
						this->typeRegistry.registerType( aliasDeclaration.name, resolvedAliasType );
					}
					break;
				}
				case ast::Node::Kind::ConstantDeclaration: {
					ast::nodes::ConstantDeclaration& constDeclaration = static_cast<ast::nodes::ConstantDeclaration&>( *declaration );
					TypeSharedPointer constResolvedType = constDeclaration.type ? this->resolveType( constDeclaration.type ) : nullptr;
					if( constResolvedType ) {
						SymbolSharedPointer constSymbol = std::make_shared<Symbol>( constDeclaration.name, Symbol::Kind::Variable, constDeclaration.source, constResolvedType );
						constSymbol->access = constDeclaration.access;
						constSymbol->isInitialized = true;
						if( constDeclaration.isGlobalVariable ) {
							constSymbol->isMutable = true;
						}
						this->currentScope->define( constDeclaration.name, constSymbol );
					}
					break;
				}
				default:
					break;
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration && declaration->kind == ast::Node::Kind::TraitDeclaration ) {
				this->analyzeTraitDeclaration( static_cast<ast::nodes::TraitDeclaration&>( *declaration ) );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration && declaration->kind == ast::Node::Kind::InterfaceDeclaration ) {
				this->analyzeInterfaceDeclaration( static_cast<ast::nodes::InterfaceDeclaration&>( *declaration ) );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& declaration : program.declarations ) {
			if( declaration == nullptr || declaration->kind != ast::Node::Kind::ClassDeclaration ) {
				continue;
			}
			ast::nodes::ClassDeclaration& classDeclaration = static_cast<ast::nodes::ClassDeclaration&>( *declaration );
			ClassTypeSharedPointer classType = std::dynamic_pointer_cast<ClassType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Class, classDeclaration.name, classDeclaration.source, &classDeclaration ) );
			if( classType == nullptr || classType->methods.empty() == false ) {
				continue;
			}
			this->pushScope( Scope::Kind::Class );
			this->currentScope->classType = classType;
			std::vector<std::pair<std::string, TypeSharedPointer>> savedPreregClassGenericTypes;
			for( TypeSharedPointer& genericParameter : classType->genericParameters ) {
				TypeSharedPointer existing = this->typeRegistry.lookupType( genericParameter->name );
				savedPreregClassGenericTypes.emplace_back( genericParameter->name, existing );
				this->typeRegistry.registerType( genericParameter->name, genericParameter );
			}
			for( ast::nodes::DeclarationSharedPointer& method : classDeclaration.methods ) {
				if( method->kind != ast::Node::Kind::FunctionDeclaration ) {
					continue;
				}
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
				std::vector<std::pair<std::string, TypeSharedPointer>> savedClassGenericsForStatic;
				if( functionDeclaration.isStatic ) {
					for( TypeSharedPointer& classGenericParameter : classType->genericParameters ) {
						savedClassGenericsForStatic.emplace_back( classGenericParameter->name, classGenericParameter );
						this->typeRegistry.unregisterType( classGenericParameter->name );
					}
				}
				std::vector<std::string> preregMethodGenericNames;
				for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDeclaration.genericParameters ) {
					GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
					this->typeRegistry.registerType( genericParameter->name, genericParameterType );
					preregMethodGenericNames.push_back( genericParameter->name );
				}
				std::vector<TypeSharedPointer> methodParameterTypes;
				std::vector<std::string> methodParameterNames;
				size_t methodRequiredParamCount = 0;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDeclaration.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterResolvedType = this->resolveType( parameter->type );
					methodParameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
					methodParameterNames.push_back( parameter->name );
					if( parameter->defaultValue == nullptr && parameter->isVariadic == false && parameter->isKeyword == false ) {
						methodRequiredParamCount++;
					}
				}
				TypeSharedPointer methodReturnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer methodFunctionType = this->typeRegistry.makeFunction( methodParameterTypes, methodReturnType );
				FunctionTypeSharedPointer methodFuncTypeCast = std::static_pointer_cast<FunctionType>( methodFunctionType );
				methodFuncTypeCast->parameterNames = std::move( methodParameterNames );
				methodFuncTypeCast->requiredParameterCount = methodRequiredParamCount;
				methodFuncTypeCast->genericParameterNames = std::move( preregMethodGenericNames );
				MethodInfo methodInformation;
				methodInformation.access = functionDeclaration.access;
				methodInformation.isFinal = functionDeclaration.isFinal;
				methodInformation.isOverride = functionDeclaration.isOverride;
				methodInformation.isProperty = functionDeclaration.isProperty;
				methodInformation.isStatic = functionDeclaration.isStatic;
				methodInformation.isVirtual = functionDeclaration.isVirtual || functionDeclaration.isAbstract;
				methodInformation.isNative = functionDeclaration.isNative;
				methodInformation.name = functionDeclaration.name;
				methodInformation.type = methodFunctionType;
				methodInformation.virtualTableIndex = -1;
				classType->methods.push_back( methodInformation );
				for( const std::string& genericName : preregMethodGenericNames ) {
					this->typeRegistry.unregisterType( genericName );
				}
				for( const std::pair<std::string, TypeSharedPointer>& savedGeneric : savedClassGenericsForStatic ) {
					this->typeRegistry.registerType( savedGeneric.first, savedGeneric.second );
				}
			}
			this->popScope();
			for( const std::pair<std::string, TypeSharedPointer>& saved : savedPreregClassGenericTypes ) {
				if( saved.second != nullptr ) {
					this->typeRegistry.registerType( saved.first, saved.second );
				}
				else {
					this->typeRegistry.unregisterType( saved.first );
				}
			}
		}
		for( size_t passIndex = 0; passIndex < program.declarations.size(); passIndex++ ) {
			ast::nodes::DeclarationSharedPointer& declaration = program.declarations[passIndex];
			if( declaration != nullptr && declaration->kind == ast::Node::Kind::StructDeclaration ) {
				this->analyzeDeclaration( declaration );
			}
		}
		for( size_t passIndex = 0; passIndex < program.declarations.size(); passIndex++ ) {
			ast::nodes::DeclarationSharedPointer& declaration = program.declarations[passIndex];
			if( declaration != nullptr && declaration->kind == ast::Node::Kind::ClassDeclaration ) {
				ast::nodes::ClassDeclaration& classDeclaration = static_cast<ast::nodes::ClassDeclaration&>( *declaration );
				if( classDeclaration.baseClassType == nullptr ) {
					this->analyzeDeclaration( declaration );
				}
			}
			else if( declaration != nullptr && declaration->kind == ast::Node::Kind::EnumDeclaration ) {
				this->analyzeDeclaration( declaration );
			}
		}
		for( size_t passIndex = 0; passIndex < program.declarations.size(); passIndex++ ) {
			ast::nodes::DeclarationSharedPointer& declaration = program.declarations[passIndex];
			if( declaration != nullptr && declaration->kind == ast::Node::Kind::ClassDeclaration ) {
				ast::nodes::ClassDeclaration& classDeclaration = static_cast<ast::nodes::ClassDeclaration&>( *declaration );
				if( classDeclaration.baseClassType != nullptr ) {
					this->analyzeDeclaration( declaration );
				}
			}
		}
		for( size_t passIndex = 0; passIndex < program.declarations.size(); passIndex++ ) {
			ast::nodes::DeclarationSharedPointer& declaration = program.declarations[passIndex];
			if( declaration == nullptr ) {
				continue;
			}
			if( declaration->kind == ast::Node::Kind::ClassDeclaration ||
				declaration->kind == ast::Node::Kind::EnumDeclaration ||
				declaration->kind == ast::Node::Kind::InterfaceDeclaration ||
				declaration->kind == ast::Node::Kind::StructDeclaration ||
				declaration->kind == ast::Node::Kind::TraitDeclaration ) {
				continue;
			}
			this->analyzeDeclaration( declaration );
		}
		return this->diagnostic.hasErrors() == false;
	}
	
	void Analyzer::analyzeAssignStatement( ast::nodes::AssignStatement& statement ) {
		this->isAnalyzingAssignTarget_ = true;
		TypeSharedPointer targetType = this->analyzeExpression( statement.target );
		this->isAnalyzingAssignTarget_ = false;
		TypeSharedPointer savedExpectedTypeHint = this->expectedTypeHint;
		this->expectedTypeHint = targetType;
		TypeSharedPointer valueType = this->analyzeExpression( statement.value );
		this->expectedTypeHint = savedExpectedTypeHint;
		if( statement.target->kind == ast::Node::Kind::IdentifierExpression ) {
			ast::nodes::IdentifierExpression& identifierExpression = static_cast<ast::nodes::IdentifierExpression&>( *statement.target );
			std::vector<SymbolSharedPointer> variableCandidates = this->preferLocalModuleSymbols( identifierExpression.name, this->currentScope->lookupAll( identifierExpression.name ) );
			SymbolSharedPointer variableSymbol = variableCandidates.empty() ? nullptr : variableCandidates[0];
			if( variableSymbol && variableSymbol->isMutable == false ) {
				std::string immutableErrorMessage = fmt::format( "cannot assign to immutable variable \"{}\"", identifierExpression.name );
				this->diagnostic.error( statement.source, immutableErrorMessage, "declare with \"mut\" to make it mutable" );
			}
			if( variableSymbol && variableSymbol->ownership->isMoved ) {
				std::string movedErrorMessage = fmt::format( "use of moved value \"{}\"", identifierExpression.name );
				this->diagnostic.error( statement.source, movedErrorMessage );
			}
			if( variableSymbol ) {
				variableSymbol->isInitialized = true;
			}
		}
		if( statement.target->kind == ast::Node::Kind::MemberAccessExpression ) {
			ast::nodes::MemberAccessExpression& memberExpression = static_cast<ast::nodes::MemberAccessExpression&>( *statement.target );
			if( this->isReservedMetadataName( memberExpression.member ) ) {
				std::string readonlyMetadataErrorMessage = fmt::format( "cannot assign to read-only metadata field \"{}\"", memberExpression.member );
				this->diagnostic.error( statement.source, readonlyMetadataErrorMessage );
			}
			if( targetType ) {
				TypeSharedPointer objectType = this->analyzeExpression( memberExpression.object );
				if( objectType && objectType->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer classTypeReference = std::static_pointer_cast<ClassType>( objectType );
					FieldInfo* fieldInformation = classTypeReference->findField( memberExpression.member );
					if( fieldInformation && fieldInformation->isReadonly ) {
						bool isInsideConstructor = false;
						if( this->currentScope->classType && this->currentScope->classType->kind == Type::Kind::Class ) {
							ScopeSharedPointer parentScope = this->currentScope->parent();
							if( parentScope && parentScope->classType == this->currentScope->classType ) {
								isInsideConstructor = true;
							}
						}
						if( isInsideConstructor == false ) {
							std::string readonlyErrorMessage = fmt::format( "cannot assign to readonly field \"{}\" of class \"{}\"", memberExpression.member, classTypeReference->name );
							this->diagnostic.error( statement.source, readonlyErrorMessage );
						}
					}
					if( fieldInformation ) {
						fieldInformation->isInitialized = true;
					}
				}
			}
		}
		if( this->isRejectedCallableConversion( targetType, statement.value, valueType ) ) {
			std::string callableConversionErrorMessage = fmt::format( "cannot assign runtime function value of type \"{}\" to Callable \"{}\": only compile-time function symbols, lambdas, and method references can convert to Callable", valueType->toString(), targetType->toString() );
			this->diagnostic.error( statement.source, callableConversionErrorMessage );
		}
		else if( targetType && valueType &&
			this->isExpectedTypeCompatibleWithArgument( targetType, statement.value, valueType ) == false ) {
			std::string assignErrorMessage = fmt::format( "cannot assign value of type \"{}\" to target of type \"{}\"", valueType->toString(), targetType->toString() );
			this->diagnostic.error( statement.source, assignErrorMessage );
		}
	}
	
	TypeSharedPointer Analyzer::analyzeBinaryExpression( ast::nodes::BinaryExpression& expression ) {
		TypeSharedPointer leftSideType = this->analyzeExpression( expression.left );
		TypeSharedPointer rightSideType = this->analyzeExpression( expression.right );
		if( leftSideType == nullptr || rightSideType == nullptr ) {
			return this->typeRegistry.getError();
		}
		switch( expression.operation ) {
			case token::Type::Ampersand:
			case token::Type::Caret:
			case token::Type::Pipe:
			case token::Type::ShiftLeft:
			case token::Type::ShiftRight: {
				if( leftSideType->isIntegral() && rightSideType->isIntegral() ) {
					return leftSideType;
				}
				this->diagnostic.error( expression.source, "bitwise operators require integer operands" );
				return this->typeRegistry.getError();
			}
			case token::Type::Equal:
			case token::Type::GreaterThan:
			case token::Type::GreaterThanEqual:
			case token::Type::LessThan:
			case token::Type::LessThanEqual:
			case token::Type::NotEqual: {
				std::function<bool( const TypeSharedPointer& )> isStringComparisonType = []( const TypeSharedPointer& comparisonType ) -> bool {
					if( comparisonType == nullptr ) {
						return false;
					}
					return comparisonType->kind == Type::Kind::String ||
						( comparisonType->kind == Type::Kind::Class && comparisonType->qualified == qualname::String );
				};
				std::function<bool( const TypeSharedPointer& )> isBooleanComparisonType = []( const TypeSharedPointer& comparisonType ) -> bool {
					if( comparisonType == nullptr ) {
						return false;
					}
					return comparisonType->kind == Type::Kind::Bool ||
						( comparisonType->kind == Type::Kind::Class && comparisonType->qualified == qualname::Boolean );
				};
				std::function<bool( const TypeSharedPointer& )> isNumericComparisonType = []( const TypeSharedPointer& comparisonType ) -> bool {
					if( comparisonType == nullptr ) {
						return false;
					}
					return comparisonType->isNumeric() ||
						( comparisonType->kind == Type::Kind::Class && ( qualname::isIntegerOop( comparisonType->qualified ) || qualname::isFloatOop( comparisonType->qualified ) ) );
				};
				bool isStringLikeComparisonType = isStringComparisonType( leftSideType ) || isStringComparisonType( rightSideType );
				bool isNumericLikeComparisonType = isNumericComparisonType( leftSideType ) || isNumericComparisonType( rightSideType );
				bool isBooleanLikeComparisonType = isBooleanComparisonType( leftSideType ) || isBooleanComparisonType( rightSideType );
				if( isStringLikeComparisonType && ( isNumericLikeComparisonType || isBooleanLikeComparisonType ) ) {
					std::string compareErrorMessage = fmt::format( "cannot compare types \"{}\" and \"{}\"", leftSideType->toString(), rightSideType->toString() );
					this->diagnostic.error( expression.source, compareErrorMessage );
					return this->typeRegistry.getBool();
				}
				if( leftSideType->kind == Type::Kind::Class || leftSideType->kind == Type::Kind::Struct ) {
					ClassTypeSharedPointer leftSideClassType = std::dynamic_pointer_cast<ClassType>( leftSideType );
					if( leftSideClassType ) {
						bool isEqualityOp = expression.operation == token::Type::Equal || expression.operation == token::Type::NotEqual;
						bool isRelationalOp = expression.operation == token::Type::LessThan || expression.operation == token::Type::GreaterThan ||
							expression.operation == token::Type::LessThanEqual || expression.operation == token::Type::GreaterThanEqual;
						bool isOopWrapperType = qualname::isOopWrapper( leftSideClassType->qualified );
						if( isEqualityOp && ( leftSideClassType->implementsInterface( qualname::Equatable ) || isOopWrapperType ) ) {
							return this->typeRegistry.getBool();
						}
						if( isRelationalOp && ( leftSideClassType->implementsInterface( qualname::Comparable ) || isOopWrapperType ) ) {
							return this->typeRegistry.getBool();
						}
						if( isEqualityOp && leftSideClassType->findMethod( qualname::interfaces::equatable::methods::Equals ) ) {
							std::string missingInterfaceError = fmt::format( "class \"{}\" has equality methods but does not implement Equatable interface", leftSideClassType->name );
							this->diagnostic.error( expression.source, missingInterfaceError );
							return this->typeRegistry.getBool();
						}
						if( isRelationalOp && ( leftSideClassType->findMethod( qualname::interfaces::comparable::methods::GreaterThan ) || leftSideClassType->findMethod( qualname::interfaces::comparable::methods::LessThan ) ) ) {
							std::string missingInterfaceError = fmt::format( "class \"{}\" has comparison methods but does not implement Comparable interface", leftSideClassType->name );
							this->diagnostic.error( expression.source, missingInterfaceError );
							return this->typeRegistry.getBool();
						}
					}
				}
				{
					bool isEqualityOp = expression.operation == token::Type::Equal || expression.operation == token::Type::NotEqual;
					bool isNoneComparison = rightSideType->isNone() || leftSideType->isNone();
					if( isEqualityOp && isNoneComparison ) {
						return this->typeRegistry.getBool();
					}
				}
				if( leftSideType->kind == Type::Kind::Interface ) {
					bool isEqualityOp = expression.operation == token::Type::Equal || expression.operation == token::Type::NotEqual;
					if( isEqualityOp ) {
						return this->typeRegistry.getBool();
					}
				}
				if( this->typeRegistry.isComparable( leftSideType, rightSideType ) == false ) {
					std::string compareErrorMessage = fmt::format( "cannot compare types \"{}\" and \"{}\"", leftSideType->toString(), rightSideType->toString() );
					this->diagnostic.error( expression.source, compareErrorMessage );
				}
				return this->typeRegistry.getBool();
			}
			case token::Type::KeywordIn: {
				if( rightSideType->kind == Type::Kind::Class || rightSideType->kind == Type::Kind::Struct ) {
					ClassTypeSharedPointer rightSideClassType = std::dynamic_pointer_cast<ClassType>( rightSideType );
					if( rightSideClassType ) {
						if( rightSideClassType->implementsInterface( qualname::Indexable ) ) {
							return this->typeRegistry.getBool();
						}
						if( rightSideClassType->findMethod( qualname::classes::string::methods::Contains ) ) {
							std::string missingInterfaceError = fmt::format( "class \"{}\" has \"contains\" method but does not implement Indexable interface", rightSideClassType->name );
							this->diagnostic.error( expression.source, missingInterfaceError );
							return this->typeRegistry.getBool();
						}
					}
				}
				if( rightSideType->kind == Type::Kind::Interface ) {
					InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( rightSideType );
					std::vector<TypeSharedPointer> typesToCheck;
					typesToCheck.push_back( interfaceType );
					for( TypeSharedPointer& parentInterface : interfaceType->parentInterfaces ) {
						typesToCheck.push_back( parentInterface );
					}
					if( interfaceType->parentInterfaces.empty() && interfaceType->astDeclaration ) {
						for( ast::nodes::TypeNodeSharedPointer& parentNode : interfaceType->astDeclaration->parentInterfaces ) {
							std::string parentName;
							if( parentNode->kind == ast::Node::Kind::SimpleType ) {
								parentName = static_cast<ast::nodes::SimpleTypeNode&>( *parentNode ).name;
							}
							else if( parentNode->kind == ast::Node::Kind::GenericType ) {
								parentName = static_cast<ast::nodes::GenericTypeNode&>( *parentNode ).name;
							}
							if( parentName.empty() == false ) {
								TypeSharedPointer resolvedType = this->typeRegistry.lookupType( parentName );
								if( resolvedType ) {
									typesToCheck.push_back( resolvedType );
								}
							}
						}
					}
					for( TypeSharedPointer& checkType : typesToCheck ) {
						std::string checkBaseName = checkType->name;
						size_t angleBracketPosition = checkBaseName.find( '<' );
						if( angleBracketPosition != std::string::npos ) {
							checkBaseName = checkBaseName.substr( 0, angleBracketPosition );
						}
						if( checkType->qualified.find( qualname::Indexable ) == 0 || checkBaseName == qualname::interfaces::indexable::Name ) {
							return this->typeRegistry.getBool();
						}
					}
				}
				std::string inOperatorErrorMessage = fmt::format( "type \"{}\" does not support \"in\" operator; implement Indexable interface with \"contains\" method", rightSideType->toString() );
				this->diagnostic.error( expression.source, inOperatorErrorMessage );
				return this->typeRegistry.getBool();
			}
			case token::Type::KeywordIs: {
				return this->typeRegistry.getBool();
			}
			case token::Type::KeywordAnd:
			case token::Type::KeywordOr: {
				semantic::TypeSharedPointer boolType = this->typeRegistry.getBool();
				if( this->typeRegistry.isAssignable( boolType, leftSideType ) == false || this->typeRegistry.isAssignable( boolType, rightSideType ) == false ) {
					this->diagnostic.error( expression.source, "logical operators require boolean operands" );
				}
				return this->typeRegistry.getBool();
			}
			case token::Type::Minus:
			case token::Type::Percent:
			case token::Type::Plus:
			case token::Type::Power:
			case token::Type::Slash:
			case token::Type::Star: {
				bool leftIsNumeric = leftSideType->isNumeric() || descriptor::Builtin::numericOopNames.count( leftSideType->name ) > 0;
				bool rightIsNumeric = rightSideType->isNumeric() || descriptor::Builtin::numericOopNames.count( rightSideType->name ) > 0;
				if( leftSideType->kind == Type::Kind::Pointer && rightIsNumeric &&
					( expression.operation == token::Type::Plus || expression.operation == token::Type::Minus ) ) {
					if( this->currentScope->isInsideUnsafe() == false ) {
						this->diagnostic.error( expression.source, "pointer arithmetic requires \"unsafe\" block" );
					}
					return leftSideType;
				}
				if( leftIsNumeric && rightIsNumeric ) {
					bool leftIsFloat = leftSideType->isFloatingPoint() || descriptor::Builtin::floatOopNames.count( leftSideType->name ) > 0;
					bool rightIsFloat = rightSideType->isFloatingPoint() || descriptor::Builtin::floatOopNames.count( rightSideType->name ) > 0;
					if( leftIsFloat || rightIsFloat ) {
						std::function<bool( const TypeSharedPointer& )> isFloat32Operand = []( const TypeSharedPointer& operandType ) -> bool {
							if( operandType->kind == Type::Kind::Float ) {
								FloatTypeSharedPointer floatOperandType = std::dynamic_pointer_cast<FloatType>( operandType );
								if( floatOperandType != nullptr ) {
									return floatOperandType->bitWidth == 32;
								}
								return operandType->name.find( "f32" ) != std::string::npos || operandType->name.find( "F32" ) != std::string::npos;
							}
							return operandType->qualified == qualname::F32;
						};
						if( isFloat32Operand( leftSideType ) && isFloat32Operand( rightSideType ) ) {
							return this->typeRegistry.getFloat32();
						}
						return this->typeRegistry.getFloat64();
					}
					return this->typeRegistry.getInteger64();
				}
				if( expression.operation == token::Type::Plus && ( leftSideType->kind == Type::Kind::String || leftSideType->qualified == qualname::String ) ) {
					return leftSideType;
				}
				if( leftSideType->kind == Type::Kind::Class || leftSideType->kind == Type::Kind::Struct ) {
					ClassTypeSharedPointer leftSideClassType = std::dynamic_pointer_cast<ClassType>( leftSideType );
					if( leftSideClassType ) {
						for( const qualname::OperatorMapping& mapping : qualname::ArithmeticMappings ) {
							if( mapping.tokenType != ( int ) expression.operation ) continue;
							if( leftSideClassType->implementsInterface( mapping.interfaceQualified ) ) {
								return leftSideType;
							}
							if( leftSideClassType->findMethod( mapping.methodName ) ) {
								std::string missingInterfaceError = fmt::format( "class \"{}\" has \"{}\" method but does not implement {} interface", leftSideClassType->name, mapping.methodName, mapping.interfaceName );
								this->diagnostic.error( expression.source, missingInterfaceError );
								return leftSideType;
							}
							break;
						}
					}
				}
				std::string operationString = token::toString( expression.operation );
				std::string leftTypeString = leftSideType->toString();
				std::string rightTypeString = rightSideType->toString();
				std::string binaryErrorMessage = fmt::format( "invalid operands to binary \"{}\": \"{}\" and \"{}\"", operationString, leftTypeString, rightTypeString );
				this->diagnostic.error( expression.source, binaryErrorMessage );
				return this->typeRegistry.getError();
			}
			default: {
				return this->typeRegistry.getError();
			}
		}
	}
	
	TypeSharedPointer Analyzer::analyzeCallExpression( ast::nodes::CallExpression& expression ) {
		TypeSharedPointer calleeType = this->analyzeExpression( expression.callee );
		if( calleeType == nullptr || calleeType->isError() ) {
			return this->typeRegistry.getError();
		}
		if( calleeType->kind == Type::Kind::Callable ) {
			CallableTypeSharedPointer callableType = std::static_pointer_cast<CallableType>(calleeType);
			for( size_t index = 0; index < expression.arguments.size(); index++ ) {
				TypeSharedPointer savedExpectedTypeHint = this->expectedTypeHint;
				if( index < callableType->parameterTypes.size() ) {
					this->expectedTypeHint = callableType->parameterTypes[index];
				}
				else {
					this->expectedTypeHint = nullptr;
				}
				TypeSharedPointer argumentType = this->analyzeExpression( expression.arguments[index] );
				this->expectedTypeHint = savedExpectedTypeHint;
				if( index < callableType->parameterTypes.size() && argumentType &&
					this->isExpectedTypeCompatibleWithArgument( callableType->parameterTypes[index], expression.arguments[index], argumentType ) == false ) {
					std::string expectedTypeName = callableType->parameterTypes[index]->toString();
					std::string foundTypeName = argumentType->toString();
					std::string argumentMismatchErrorMessage = fmt::format( "argument type mismatch: expected \"{}\" but found \"{}\"", expectedTypeName, foundTypeName );
					this->diagnostic.error( expression.arguments[index]->source, argumentMismatchErrorMessage );
				}
			}
			return callableType->returnType;
		}
		if( calleeType->kind != Type::Kind::Function ) {
			if( calleeType->kind == Type::Kind::Interface || calleeType->kind == Type::Kind::Trait ) {
				std::string errorMessage = fmt::format( "cannot instantiate {} \"{}\"", calleeType->kind == Type::Kind::Interface ? "interface" : "trait", calleeType->name );
				this->diagnostic.error( expression.source, errorMessage );
				return this->typeRegistry.getError();
			}
			if( calleeType->kind == Type::Kind::Class ) {
				ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( calleeType );
				if( expression.callee->kind == ast::Node::Kind::ParentExpression ) {
					for( ast::nodes::ExpressionSharedPointer& argumentExpression : expression.arguments ) {
						this->analyzeExpression( argumentExpression );
					}
					return this->typeRegistry.getVoid();
				}
				if( classType->isAbstract ) {
					std::string errorMessage = fmt::format( "cannot instantiate abstract class \"{}\"", calleeType->name );
					this->diagnostic.error( expression.source, errorMessage );
					return this->typeRegistry.getError();
				}
				std::string errorMessage = fmt::format( "class \"{}\" is not invokeable", calleeType->name );
				this->diagnostic.error( expression.source, errorMessage );
				return this->typeRegistry.getError();
			}
			if( calleeType->kind == Type::Kind::Struct ) {
				std::string errorMessage = fmt::format( "struct \"{}\" is not invokeable", calleeType->name );
				this->diagnostic.error( expression.source, errorMessage );
				return this->typeRegistry.getError();
			}
			this->diagnostic.error( expression.source, "expression is not callable" );
			return this->typeRegistry.getError();
		}
		FunctionTypeSharedPointer functionType = std::static_pointer_cast<FunctionType>( calleeType );
		if( functionType->genericParameterNames.empty() == false ) {
			std::string calleeName = "anonymous";
			if( expression.callee->kind == ast::Node::Kind::IdentifierExpression ) {
				calleeName = static_cast<ast::nodes::IdentifierExpression&>( *expression.callee ).name;
			}
			if( expression.typeArguments.empty() ) {
				std::string genericErrorMessage = fmt::format( "generic function \"{}\" requires explicit type arguments: {}<{}>(…)", calleeName, calleeName, fmt::join( functionType->genericParameterNames, ", " ) );
				this->diagnostic.error( expression.source, genericErrorMessage );
				return this->typeRegistry.getError();
			}
			if( expression.typeArguments.size() != functionType->genericParameterNames.size() ) {
				std::string countErrorMessage = fmt::format( "generic function \"{}\" expects {} type argument(s) but {} provided", calleeName, functionType->genericParameterNames.size(), expression.typeArguments.size() );
				this->diagnostic.error( expression.source, countErrorMessage );
				return this->typeRegistry.getError();
			}
		}
		if( expression.callee->kind == ast::Node::Kind::IdentifierExpression ) {
			ast::nodes::IdentifierExpression& identifierCallee = static_cast<ast::nodes::IdentifierExpression&>( *expression.callee );
			std::vector<SymbolSharedPointer> overloadCandidates = this->preferLocalModuleSymbols( identifierCallee.name, this->currentScope->lookupAll( identifierCallee.name ) );
			if( overloadCandidates.size() > 1 ) {
				
				// Determine the preferred source module: if candidates come from different
				// modules, only consider those from the same module as the first candidate.
				// This prevents false ambiguity when two unrelated functions (e.g. an extern
				// C wrapper and a pure Uranite implementation) share the same short name.
				std::string preferredOrigin;
				for( const SymbolSharedPointer& candidate : overloadCandidates ) {
					if( candidate->kind == Symbol::Kind::Function && candidate->typeref != nullptr && candidate->typeref->kind == Type::Kind::Function ) {
						preferredOrigin = candidate->source && !candidate->source->filename.empty() ? candidate->source->filename : "";
						break;
					}
				}
				std::vector<TypeSharedPointer> argumentTypes;
				for( ast::nodes::ExpressionSharedPointer& argument : expression.arguments ) {
					argumentTypes.push_back( this->analyzeExpression( argument ) );
				}
				size_t argumentCount = argumentTypes.size();
				int bestScore = -1;
				FunctionTypeSharedPointer bestFunctionType = nullptr;
				SymbolSharedPointer bestSymbol = nullptr;
				bool bestIsExactArity = false;
				bool ambiguous = false;
				for( const SymbolSharedPointer& candidate : overloadCandidates ) {
					if( candidate->kind != Symbol::Kind::Function || candidate->typeref == nullptr || candidate->typeref->kind != Type::Kind::Function ) {
						continue;
					}
					std::string candidateOrigin = candidate->source && !candidate->source->filename.empty() ? candidate->source->filename : "";
					if( preferredOrigin.empty() == false && candidateOrigin != preferredOrigin ) {
						continue;
					}
					FunctionTypeSharedPointer candidateFunction = std::static_pointer_cast<FunctionType>( candidate->typeref );
					size_t candidateFixedParamCount;
					if( candidateFunction->variadicParameterIndex >= 0 ) {
						candidateFixedParamCount = static_cast<size_t>( candidateFunction->variadicParameterIndex );
					}
					else if( candidateFunction->keywordParameterIndex >= 0 ) {
						candidateFixedParamCount = static_cast<size_t>( candidateFunction->keywordParameterIndex );
					}
					else {
						candidateFixedParamCount = candidateFunction->parameterTypes.size();
					}
					if( argumentCount < candidateFixedParamCount ) {
						continue;
					}
					if( argumentCount > candidateFixedParamCount && candidateFunction->variadicParameterIndex < 0 && candidateFunction->isVariadic == false ) {
						continue;
					}
					int score = 0;
					bool compatible = true;
					for( size_t paramIndex = 0; paramIndex < candidateFixedParamCount && paramIndex < argumentCount; paramIndex++ ) {
						if( argumentTypes[paramIndex] == nullptr || argumentTypes[paramIndex]->isError() ) {
							continue;
						}
						if( candidateFunction->parameterTypes[paramIndex]->toString() == argumentTypes[paramIndex]->toString() ) {
							score += 2;
						}
						else if( this->isExpectedTypeCompatibleWithArgument( candidateFunction->parameterTypes[paramIndex], expression.arguments[paramIndex], argumentTypes[paramIndex] ) ) {
							score += 1;
						}
						else {
							compatible = false;
							break;
						}
					}
					if( compatible == false ) {
						continue;
					}
					bool candidateIsExactArity = ( candidateFunction->variadicParameterIndex < 0 && candidateFunction->isVariadic == false && argumentCount == candidateFunction->parameterTypes.size() );
					if( score > bestScore ) {
						bestScore = score;
						bestFunctionType = candidateFunction;
						bestSymbol = candidate;
						bestIsExactArity = candidateIsExactArity;
						ambiguous = false;
					}
					else if( score == bestScore && bestFunctionType != nullptr ) {
						if( candidateIsExactArity && bestIsExactArity == false ) {
							bestFunctionType = candidateFunction;
							bestSymbol = candidate;
							bestIsExactArity = candidateIsExactArity;
							ambiguous = false;
						}
						else if( candidateIsExactArity == false && bestIsExactArity ) {
						}
						else {
							ambiguous = true;
						}
					}
				}
				if( ambiguous ) {
					std::string ambiguousOverloadMessage = fmt::format( "ambiguous call to overloaded function \"{}\"", identifierCallee.name );
					this->diagnostic.error( expression.source, ambiguousOverloadMessage );
				}
				if( bestFunctionType != nullptr ) {
					functionType = bestFunctionType;
					calleeType = bestFunctionType;
					identifierCallee.resolvedSymbol = bestSymbol;
				}
			}
		}
		size_t fixedParamCount;
		if( functionType->variadicParameterIndex >= 0 ) {
			fixedParamCount = static_cast<size_t>( functionType->variadicParameterIndex );
		}
		else if( functionType->keywordParameterIndex >= 0 ) {
			fixedParamCount = static_cast<size_t>( functionType->keywordParameterIndex );
		}
		else {
			fixedParamCount = functionType->parameterTypes.size();
		}
		size_t positionalArgCount = expression.arguments.size();
		size_t matchedKeywordArgCount = 0;
		for( const ast::nodes::KeywordArgument& kwarg : expression.keywordArguments ) {
			for( size_t paramIndex = 0; paramIndex < functionType->parameterNames.size(); paramIndex++ ) {
				if( functionType->parameterNames[paramIndex] == kwarg.name ) {
					matchedKeywordArgCount++;
					break;
				}
			}
		}
		size_t totalSuppliedArgCount = positionalArgCount + matchedKeywordArgCount;
		size_t minimumRequiredArgCount = functionType->requiredParameterCount;
		if( totalSuppliedArgCount < minimumRequiredArgCount ) {
			std::string expectedCount = std::to_string( minimumRequiredArgCount );
			std::string actualCount = std::to_string( totalSuppliedArgCount );
			std::string argumentUnderflowErrorMessage = fmt::format( "expected at least {} arguments but got {}", expectedCount, actualCount );
			this->diagnostic.error( expression.source, argumentUnderflowErrorMessage );
		}
		else if( positionalArgCount > fixedParamCount && functionType->variadicParameterIndex < 0 && functionType->isVariadic == false ) {
			std::string expectedCount = std::to_string( fixedParamCount );
			std::string actualCount = std::to_string( positionalArgCount );
			std::string argumentOverflowErrorMessage = fmt::format( "expected {} arguments but got {}", expectedCount, actualCount );
			this->diagnostic.error( expression.source, argumentOverflowErrorMessage );
		}
		if( expression.keywordArguments.empty() == false && functionType->keywordParameterIndex < 0 && functionType->keywordOnlyParamNames.empty() ) {
			bool hasUnmatchedKeywordArg = false;
			for( const ast::nodes::KeywordArgument& kwarg : expression.keywordArguments ) {
				bool matched = false;
				for( const std::string& paramName : functionType->parameterNames ) {
					if( paramName == kwarg.name ) {
						matched = true;
						break;
					}
				}
				if( matched == false ) {
					std::string unknownKwargMessage = fmt::format( "unknown keyword argument \"{}\"", kwarg.name );
					this->diagnostic.error( kwarg.source, unknownKwargMessage );
					hasUnmatchedKeywordArg = true;
				}
			}
			if( hasUnmatchedKeywordArg && functionType->parameterNames.empty() ) {
				this->diagnostic.error( expression.source, "function does not accept keyword arguments" );
			}
		}
		std::unordered_map<std::string, TypeSharedPointer> genericSubstitutionMap;
		if( functionType->genericParameterNames.empty() == false && expression.typeArguments.empty() == false ) {
			for( size_t genericIndex = 0; genericIndex < functionType->genericParameterNames.size(); genericIndex++ ) {
				TypeSharedPointer resolvedTypeArg = this->resolveType( expression.typeArguments[genericIndex] );
				if( resolvedTypeArg != nullptr ) {
					genericSubstitutionMap[functionType->genericParameterNames[genericIndex]] = resolvedTypeArg;
				}
			}
		}
		for( size_t index = 0; index < fixedParamCount && index < positionalArgCount; index++ ) {
			TypeSharedPointer expectedType = functionType->parameterTypes[index];
			if( genericSubstitutionMap.empty() == false ) {
				expectedType = this->substituteGenericParameters( expectedType, genericSubstitutionMap );
			}
			TypeSharedPointer savedExpectedTypeHint = this->expectedTypeHint;
			this->expectedTypeHint = expectedType;
			TypeSharedPointer argumentType = this->analyzeExpression( expression.arguments[index] );
			this->expectedTypeHint = savedExpectedTypeHint;
			if( argumentType &&
				this->isExpectedTypeCompatibleWithArgument( expectedType, expression.arguments[index], argumentType ) == false ) {
				std::string expectedTypeName = expectedType->toString();
				std::string foundTypeName = argumentType->toString();
				std::string functionArgumentMismatchErrorMessage = fmt::format( "argument type mismatch: expected \"{}\" but found \"{}\"", expectedTypeName, foundTypeName );
				this->diagnostic.error( expression.arguments[index]->source, functionArgumentMismatchErrorMessage );
			}
		}
		if( functionType->variadicParameterIndex >= 0 && functionType->variadicElementType ) {
			size_t variadicEndIndex = positionalArgCount;
			for( size_t index = fixedParamCount; index < variadicEndIndex; index++ ) {
				TypeSharedPointer argumentType = this->analyzeExpression( expression.arguments[index] );
				if( argumentType && argumentType->name.find( qualname::classes::args::Prefix ) == 0 ) {
					std::string expectedTypeName = functionType->variadicElementType->toString();
					std::string foundTypeName = argumentType->toString();
					std::string variadicDirectPassErrorMessage = fmt::format( "variadic argument type mismatch: expected \"{}\" but found \"{}\", use keyword arguments (e.g. args=args) or unpack expression (*args)", expectedTypeName, foundTypeName );
					this->diagnostic.error( expression.arguments[index]->source, variadicDirectPassErrorMessage );
					continue;
				}
				if( argumentType && this->typeRegistry.isAssignable( functionType->variadicElementType, argumentType ) == false ) {
					std::string expectedTypeName = functionType->variadicElementType->toString();
					std::string foundTypeName = argumentType->toString();
					std::string variadicMismatchErrorMessage = fmt::format( "variadic argument type mismatch: expected \"{}\" but found \"{}\"", expectedTypeName, foundTypeName );
					this->diagnostic.error( expression.arguments[index]->source, variadicMismatchErrorMessage );
				}
			}
			for( size_t index = variadicEndIndex; index < positionalArgCount; index++ ) {
				this->diagnostic.error( expression.arguments[index]->source, "parameters after variadic parameter must be passed as keyword arguments" );
			}
		}
		else {
			for( size_t index = fixedParamCount; index < positionalArgCount; index++ ) {
				this->analyzeExpression( expression.arguments[index] );
			}
		}
		if( functionType->keywordParameterIndex >= 0 && functionType->keywordValueType ) {
			std::unordered_set<std::string> seenKeywords;
			for( ast::nodes::KeywordArgument& kwarg : expression.keywordArguments ) {
				TypeSharedPointer valueType = this->analyzeExpression( kwarg.value );
				if( valueType && this->typeRegistry.isAssignable( functionType->keywordValueType, valueType ) == false ) {
					std::string expectedTypeName = functionType->keywordValueType->toString();
					std::string foundTypeName = valueType->toString();
					std::string kwargMismatchErrorMessage = fmt::format( "keyword argument \"{}\" type mismatch: expected \"{}\" but found \"{}\"", kwarg.name, expectedTypeName, foundTypeName );
					this->diagnostic.error( kwarg.source, kwargMismatchErrorMessage );
				}
				if( seenKeywords.count( kwarg.name ) ) {
					std::string duplicateKwargMessage = fmt::format( "duplicate keyword argument \"{}\"", kwarg.name );
					this->diagnostic.error( kwarg.source, duplicateKwargMessage );
				}
				seenKeywords.insert( kwarg.name );
			}
		}
		else if( functionType->keywordOnlyParamNames.empty() == false ) {
			std::unordered_set<std::string> seenKeywords;
			for( ast::nodes::KeywordArgument& kwarg : expression.keywordArguments ) {
				TypeSharedPointer valueType = this->analyzeExpression( kwarg.value );
				bool found = false;
				for( size_t kwIdx = 0; kwIdx < functionType->keywordOnlyParamNames.size(); kwIdx++ ) {
					if( functionType->keywordOnlyParamNames[kwIdx] == kwarg.name ) {
						found = true;
						if( valueType && functionType->keywordOnlyParamTypes[kwIdx] && this->typeRegistry.isAssignable( functionType->keywordOnlyParamTypes[kwIdx], valueType ) == false ) {
							std::string expectedTypeName = functionType->keywordOnlyParamTypes[kwIdx]->toString();
							std::string foundTypeName = valueType->toString();
							std::string kwargMismatchMessage = fmt::format( "keyword argument \"{}\" type mismatch: expected \"{}\" but found \"{}\"", kwarg.name, expectedTypeName, foundTypeName );
							this->diagnostic.error( kwarg.source, kwargMismatchMessage );
						}
						break;
					}
				}
				if( found == false ) {
					if( functionType->variadicParameterIndex >= 0 && static_cast<size_t>( functionType->variadicParameterIndex ) < functionType->parameterNames.size() && functionType->parameterNames[functionType->variadicParameterIndex] == kwarg.name ) {
						TypeSharedPointer expectedVariadicType = functionType->parameterTypes[functionType->variadicParameterIndex];
						if( valueType && expectedVariadicType && this->typeRegistry.isAssignable( expectedVariadicType, valueType ) == false ) {
							std::string expectedTypeName = expectedVariadicType->toString();
							std::string foundTypeName = valueType->toString();
							std::string kwargMismatchMessage = fmt::format( "variadic keyword argument \"{}\" type mismatch: expected \"{}\" but found \"{}\"", kwarg.name, expectedTypeName, foundTypeName );
							this->diagnostic.error( kwarg.source, kwargMismatchMessage );
						}
					}
					else {
						std::string unknownKwargMessage = fmt::format( "unknown keyword argument \"{}\"", kwarg.name );
						this->diagnostic.error( kwarg.source, unknownKwargMessage );
					}
				}
				if( seenKeywords.count( kwarg.name ) ) {
					std::string duplicateMessage = fmt::format( "duplicate keyword argument \"{}\"", kwarg.name );
					this->diagnostic.error( kwarg.source, duplicateMessage );
				}
				seenKeywords.insert( kwarg.name );
			}
		}
		else {
			for( ast::nodes::KeywordArgument& kwarg : expression.keywordArguments ) {
				this->analyzeExpression( kwarg.value );
			}
		}
		if( functionType->exceptionTypes.empty() == false && this->isInsideTryBlock == false ) {
			std::string raisedTypes;
			for( size_t index = 0; index < functionType->exceptionTypes.size(); index++ ) {
				if( index > 0 ) {
					std::string raisedTypesList = fmt::format( "{}, ", raisedTypes );
					raisedTypes = fmt::format( "{}{}", raisedTypesList, functionType->exceptionTypes[index]->name );
				}
				else {
					raisedTypes = functionType->exceptionTypes[index]->name;
				}
			}
			bool callerRaises = false;
			for( TypeSharedPointer& raisedType : this->currentExceptionTypes ) {
				for( TypeSharedPointer& functionRaisedType : functionType->exceptionTypes ) {
					if( raisedType->equals( functionRaisedType ) ) {
						callerRaises = true;
						break;
					}
				}
				if( callerRaises ) {
					break;
				}
			}
			if( callerRaises == false ) {
				std::string exceptionSafetyErrorMessage = fmt::format( "call to function that raises \"{}\" must be wrapped in try/except or caller must declare \"raises\"", raisedTypes );
				this->diagnostic.error( expression.source, exceptionSafetyErrorMessage );
			}
		}
		TypeSharedPointer resultReturnType = functionType->returnType;
		if( genericSubstitutionMap.empty() == false ) {
			resultReturnType = this->substituteGenericParameters( resultReturnType, genericSubstitutionMap );
		}
		return resultReturnType;
	}
	
	void Analyzer::analyzeClassDeclaration( ast::nodes::ClassDeclaration& declaration ) {
		this->validateReservedMetadataName( declaration.name, declaration.source );
		ClassTypeSharedPointer classType = std::dynamic_pointer_cast<ClassType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Class, declaration.name, declaration.source, &declaration ) );
		if( classType == nullptr ) {
			return;
		}
		std::unordered_set<std::string> savedCurrentGenericParams = this->currentGenericParameterNames;
		for( ast::nodes::GenericParameterSharedPointer& gp : declaration.genericParameters ) {
			this->currentGenericParameterNames.insert( gp->name );
		}
		classType->isAbstract = declaration.isAbstract;
		classType->isFinal = declaration.isFinal;
		classType->isReadonly = declaration.isReadonly;
		
		// Register generic type parameters early so they resolve in base/interface types
		// Generic parameters were pre-registered in this->registerTypeDeclaration; rebuild with constraints
		classType->genericParameters.clear();
		std::vector<std::pair<std::string, TypeSharedPointer>> savedClassGenericTypesForRestore;
		for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			TypeSharedPointer existing = this->typeRegistry.lookupType( genericParameter->name );
			savedClassGenericTypesForRestore.emplace_back( genericParameter->name, existing );
			GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
			for( ast::nodes::TypeNodeSharedPointer& constraint : genericParameter->constraints ) {
				TypeSharedPointer resolvedConstraintType = this->resolveType( constraint );
				if( resolvedConstraintType && resolvedConstraintType->isError() == false ) {
					if( resolvedConstraintType->kind != Type::Kind::Interface && resolvedConstraintType->kind != Type::Kind::Trait ) {
						std::string constraintWarningMessage = fmt::format( "generic constraint \"{}\" is not an interface or trait", resolvedConstraintType->name );
						this->diagnostic.warning( declaration.source, constraintWarningMessage );
					}
					genericParameterType->constraints.push_back( resolvedConstraintType );
				}
			}
			classType->genericParameters.push_back( genericParameterType );
			this->typeRegistry.registerType( genericParameter->name, genericParameterType );
		}
		if( declaration.baseClassType ) {
			TypeSharedPointer resolvedBaseType = this->resolveType( declaration.baseClassType );
			if( resolvedBaseType ) {
				if( resolvedBaseType->kind == Type::Kind::Interface ) {
					classType->interfaces.push_back( resolvedBaseType );
				}
				else if( resolvedBaseType->kind == Type::Kind::Class ) {
					classType->baseClass = resolvedBaseType;
					ClassTypeSharedPointer baseClassType = std::static_pointer_cast<ClassType>( resolvedBaseType );
					if( baseClassType->isFinal ) {
						std::string finalClassErrorMessage = fmt::format( "cannot extend final class \"{}\"", baseClassType->name );
						this->diagnostic.error( declaration.source, finalClassErrorMessage );
					}
				}
				else {
					std::string invalidBaseTypeErrorMessage = fmt::format( "base type \"{}\" is not a class or interface", resolvedBaseType->name );
					this->diagnostic.error( declaration.source, invalidBaseTypeErrorMessage );
				}
			}
		}
		for( ast::nodes::TypeNodeSharedPointer& interfaceNode : declaration.interfaces ) {
			TypeSharedPointer interfaceType = this->resolveType( interfaceNode );
			if( interfaceType ) {
				if( interfaceType->kind != Type::Kind::Interface ) {
					std::string invalidInterfaceErrorMessage = fmt::format( "\"{}\" is not an interface", interfaceType->name );
					this->diagnostic.error( declaration.source, invalidInterfaceErrorMessage );
				}
				else {
					classType->interfaces.push_back( interfaceType );
				}
			}
		}
		for( std::string& traitName : declaration.usedTraits ) {
			TraitTypeSharedPointer traitType = std::dynamic_pointer_cast<TraitType>( this->typeRegistry.lookupType( traitName ) );
			if( traitType == nullptr ) {
				std::string unknownTraitErrorMessage = fmt::format( "unknown trait \"{}\"", traitName );
				this->diagnostic.error( declaration.source, unknownTraitErrorMessage );
				continue;
			}
			if( traitType->astDeclaration ) {
				for( ast::nodes::FieldDeclarationSharedPointer& traitField : traitType->astDeclaration->fields ) {
					bool fieldExists = false;
					for( ast::nodes::FieldDeclarationSharedPointer& classField : declaration.fields ) {
						if( classField->name == traitField->name ) {
							fieldExists = true;
							break;
						}
					}
					if( fieldExists == false ) {
						declaration.fields.push_back( traitField );
					}
				}
				for( ast::nodes::DeclarationSharedPointer& traitMethod : traitType->astDeclaration->methods ) {
					ast::nodes::FunctionDeclaration& traitFunction = static_cast<ast::nodes::FunctionDeclaration&>( *traitMethod );
					bool methodExists = false;
					for( ast::nodes::DeclarationSharedPointer& classMethod : declaration.methods ) {
						if( classMethod->kind == ast::Node::Kind::FunctionDeclaration &&
							static_cast<ast::nodes::FunctionDeclaration&>( *classMethod ).name == traitFunction.name ) {
							methodExists = true;
							break;
						}
					}
					if( methodExists == false ) {
						declaration.methods.push_back( traitMethod );
					}
				}
			}
		}
		this->pushScope( Scope::Kind::Class );
		this->currentScope->classType = classType;
		classType->fields.clear();
		int fieldIndex = 0;
		if( classType->baseClass && classType->baseClass->kind == Type::Kind::Class ) {
			std::vector<ClassTypeSharedPointer> ancestors;
			ClassTypeSharedPointer baseTracker = std::static_pointer_cast<ClassType>( classType->baseClass );
			while( baseTracker ) {
				ancestors.push_back( baseTracker );
				if( baseTracker->baseClass && baseTracker->baseClass->kind == Type::Kind::Class ) {
					baseTracker = std::static_pointer_cast<ClassType>( baseTracker->baseClass );
				}
				else {
					break;
				}
			}
			std::unordered_set<std::string> addedFields;
			for( std::vector<ClassTypeSharedPointer>::reverse_iterator ancestorIterator = ancestors.rbegin(); ancestorIterator != ancestors.rend(); ++ancestorIterator ) {
				for( FieldInfo& inheritedField : ( *ancestorIterator )->fields ) {
					if( addedFields.insert( inheritedField.name ).second ) {
						classType->fields.push_back( inheritedField );
						fieldIndex++;
					}
				}
			}
		}
		for( std::shared_ptr<ast::nodes::FieldDeclarationNode>& fieldDeclaration : declaration.fields ) {
			this->validateReservedMetadataName( fieldDeclaration->name, fieldDeclaration->source );
			if( declaration.isBuiltin == false && fieldDeclaration->access == ast::AccessModifier::Default ) {
				std::string visibilityErrorMessage = fmt::format( "field \"{}\" in class \"{}\" must have an explicit visibility modifier (public, private, or protect)", fieldDeclaration->name, declaration.name );
				this->diagnostic.error( fieldDeclaration->source, visibilityErrorMessage );
			}
			for( FieldInfo& existingField : classType->fields ) {
				if( existingField.name == fieldDeclaration->name ) {
					std::string shadowWarningMessage = fmt::format( "field \"{}\" in class \"{}\" shadows inherited field", fieldDeclaration->name, declaration.name );
					this->diagnostic.warning( fieldDeclaration->source, shadowWarningMessage );
					break;
				}
			}
			TypeSharedPointer fieldType = this->resolveType( fieldDeclaration->type );
			FieldInfo fieldInformation;
			fieldInformation.name = fieldDeclaration->name;
			fieldInformation.type = fieldType ? fieldType : this->typeRegistry.getError();
			fieldInformation.access = fieldDeclaration->access;
			fieldInformation.isStatic = fieldDeclaration->isStatic;
			if( fieldDeclaration->isStatic == false ) {
				fieldInformation.index = fieldIndex++;
			}
			else {
				fieldInformation.index = -1;
			}
			classType->fields.push_back( fieldInformation );
			SymbolSharedPointer fieldSymbol = std::make_shared<Symbol>( fieldDeclaration->name, Symbol::Kind::Field, fieldDeclaration->source, fieldInformation.type );
			fieldSymbol->access = fieldDeclaration->access;
			this->currentScope->define( fieldDeclaration->name, fieldSymbol );
		}
		for( ast::nodes::DeclarationSharedPointer& constructorMethod : declaration.methods ) {
			if( constructorMethod->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& constructorFunction = static_cast<ast::nodes::FunctionDeclaration&>( *constructorMethod );
				if( constructorFunction.name == declaration.name ) {
					for( ast::nodes::FunctionParameterSharedPointer& propertyParameter : constructorFunction.parameters ) {
						if( propertyParameter->isProperty && propertyParameter->type ) {
							if( this->promotedFieldConflicts( classType, propertyParameter->name ) ) {
								this->diagnostic.error(
									propertyParameter->source,
									fmt::format( "promoted parameter \"{}\" conflicts with an existing field", propertyParameter->name )
								);
								continue;
							}
							TypeSharedPointer propertyType = this->resolveType( propertyParameter->type );
							FieldInfo propertyFieldInformation;
							propertyFieldInformation.name = propertyParameter->name;
							propertyFieldInformation.type = propertyType ? propertyType : this->typeRegistry.getError();
							propertyFieldInformation.access = propertyParameter->propertyAccess;
							propertyFieldInformation.index = fieldIndex++;
							classType->fields.push_back( propertyFieldInformation );
							SymbolSharedPointer propertySymbol = std::make_shared<Symbol>( propertyParameter->name, Symbol::Kind::Field, propertyParameter->source, propertyFieldInformation.type );
							propertySymbol->access = propertyParameter->propertyAccess;
							propertySymbol->isInitialized = true; // A promoted constructor parameter always initializes its field.
							this->currentScope->define( propertyParameter->name, propertySymbol );
						}
					}
				}
			}
		}
		if( declaration.isBuiltin == false ) {
			std::unordered_set<std::string> initializedFieldNames;
			for( FieldInfo& existingField : classType->fields ) {
				if( existingField.isInitialized ) {
					initializedFieldNames.insert( existingField.name );
				}
			}
			for( std::shared_ptr<ast::nodes::FieldDeclarationNode>& fieldDeclaration : declaration.fields ) {
				if( fieldDeclaration->defaultValue != nullptr ) {
					initializedFieldNames.insert( fieldDeclaration->name );
				}
			}
			for( ast::nodes::DeclarationSharedPointer& constructorMethod : declaration.methods ) {
				if( constructorMethod->kind == ast::Node::Kind::FunctionDeclaration ) {
					ast::nodes::FunctionDeclaration& constructorFunction = static_cast<ast::nodes::FunctionDeclaration&>( *constructorMethod );
					if( constructorFunction.name == declaration.name ) {
						this->collectConstructorInitializedFields( constructorFunction, initializedFieldNames );
					}
				}
			}
			for( FieldInfo& fieldInfo : classType->fields ) {
				fieldInfo.isInitialized = initializedFieldNames.count( fieldInfo.name ) > 0 || ( fieldInfo.type && fieldInfo.type->kind == Type::Kind::Optional );
			}
			for( const std::pair<const std::string, TypeSharedPointer>& registeredEntry : this->typeRegistry.getUserTypes() ) {
				if( registeredEntry.second->kind != Type::Kind::Class ) {
					continue;
				}
				ClassTypeSharedPointer monomorphizedClass = std::static_pointer_cast<ClassType>( registeredEntry.second );
				if( monomorphizedClass.get() == classType.get() || monomorphizedClass->astDeclaration != classType->astDeclaration ) {
					continue;
				}
				for( FieldInfo& monomorphizedField : monomorphizedClass->fields ) {
					if( initializedFieldNames.count( monomorphizedField.name ) > 0 ) {
						monomorphizedField.isInitialized = true;
					}
				}
			}
		}
		else {
			for( FieldInfo& fieldInfo : classType->fields ) {
				fieldInfo.isInitialized = true;
			}
		}
		std::unordered_set<std::string> typesBeforeClassMethods;
		for( const std::pair<const std::string, TypeSharedPointer>& entry : this->typeRegistry.getUserTypes() ) {
			typesBeforeClassMethods.insert( entry.first );
		}
		for( TypeSharedPointer& classGenericParameter : classType->genericParameters ) {
			this->typeRegistry.registerType( classGenericParameter->name, classGenericParameter );
		}
		for( ast::nodes::DeclarationSharedPointer& methodDeclaration : declaration.methods ) {
			if( declaration.isBuiltin == false && methodDeclaration->access == ast::AccessModifier::Default ) {
				if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
					ast::nodes::FunctionDeclaration& functionMethod = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
					std::string methodVisibilityErrorMessage = fmt::format( "method \"{}\" in class \"{}\" must have an explicit visibility modifier (public, private, or protect)", functionMethod.name, declaration.name );
					this->diagnostic.error( methodDeclaration->source, methodVisibilityErrorMessage );
				}
			}
			if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& promotionMethod = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
				if( promotionMethod.name != declaration.name ) {
					this->validateConstructorPromotion( promotionMethod );
				}
			}
			std::vector<std::pair<std::string, TypeSharedPointer>> savedClassGenericsForStatic;
			if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration &&
				static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration ).isStatic ) {
				for( TypeSharedPointer& classGenericParameter : classType->genericParameters ) {
					savedClassGenericsForStatic.emplace_back( classGenericParameter->name, classGenericParameter );
					this->typeRegistry.unregisterType( classGenericParameter->name );
				}
			}
			this->analyzeDeclaration( methodDeclaration );
			if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionMethod = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
				if( functionMethod.isStatic == false ) {
					bool hasSelf = false;
					for( ast::nodes::FunctionParameterSharedPointer& parameter : functionMethod.parameters ) {
						if( parameter->isSelf ) { hasSelf = true; break; }
					}
					if( hasSelf == false ) {
						std::string selfErrorMessage = fmt::format( "non-static method \"{}\" in class \"{}\" must have \"self\" as first parameter, or be declared \"static\"", functionMethod.name, declaration.name );
						this->diagnostic.error( functionMethod.source, selfErrorMessage );
					}
				}
				else {
					for( ast::nodes::FunctionParameterSharedPointer& parameter : functionMethod.parameters ) {
						if( parameter->isSelf ) {
							std::string selfErrorMessage = fmt::format( "static method \"{}\" in class \"{}\" must not have \"self\" parameter", functionMethod.name, declaration.name );
							this->diagnostic.error( parameter->source, selfErrorMessage );
							break;
						}
					}
				}
				std::vector<std::string> reresMethodGenericNames;
				for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionMethod.genericParameters ) {
					GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
					this->typeRegistry.registerType( genericParameter->name, genericParameterType );
					reresMethodGenericNames.push_back( genericParameter->name );
				}
				std::vector<TypeSharedPointer> methodParameterTypes;
				std::vector<std::string> methodParameterNames;
				std::vector<std::string> methodKeywordOnlyNames;
				std::vector<TypeSharedPointer> methodKeywordOnlyTypes;
				size_t methodRequiredParamCount = 0;
				int methodVariadicIndex = -1;
				int methodKeywordIndex = -1;
				bool methodSeenVariadic = false;
				TypeSharedPointer methodVariadicElementType = nullptr;
				TypeSharedPointer methodKeywordValueType = nullptr;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionMethod.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterType = this->resolveType( parameter->type );
					if( parameter->isVariadic ) {
						methodSeenVariadic = true;
						TypeSharedPointer elementType = parameterType;
						if( parameterType && parameterType->kind == Type::Kind::Array ) {
							elementType = std::static_pointer_cast<ArrayType>( parameterType )->elementType;
						}
						methodVariadicElementType = elementType ? elementType : this->typeRegistry.getError();
						methodVariadicIndex = static_cast<int>( methodParameterTypes.size() );
						methodParameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::args::Name, { methodVariadicElementType }, parameter->source ) );
					}
					else if( parameter->isKeyword ) {
						methodKeywordValueType = parameterType ? parameterType : this->typeRegistry.getError();
						methodKeywordIndex = static_cast<int>( methodParameterTypes.size() );
						methodParameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::kwargs::Name, { methodKeywordValueType }, parameter->source ) );
					}
					else {
						methodParameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
						if( methodSeenVariadic && parameter->defaultValue ) {
							methodKeywordOnlyNames.push_back( parameter->name );
							methodKeywordOnlyTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
						}
						if( parameter->defaultValue == nullptr ) {
							methodRequiredParamCount++;
						}
					}
					methodParameterNames.push_back( parameter->name );
				}
				TypeSharedPointer methodReturnType = functionMethod.returnType ? this->resolveType( functionMethod.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer methodFunctionType = this->typeRegistry.makeFunction( methodParameterTypes, methodReturnType );
				FunctionTypeSharedPointer methodFuncTypeCast = std::static_pointer_cast<FunctionType>( methodFunctionType );
				methodFuncTypeCast->parameterNames = std::move( methodParameterNames );
				methodFuncTypeCast->requiredParameterCount = methodRequiredParamCount;
				methodFuncTypeCast->genericParameterNames = std::move( reresMethodGenericNames );
				methodFuncTypeCast->variadicParameterIndex = methodVariadicIndex;
				methodFuncTypeCast->keywordParameterIndex = methodKeywordIndex;
				methodFuncTypeCast->variadicElementType = methodVariadicElementType;
				methodFuncTypeCast->keywordValueType = methodKeywordValueType;
				methodFuncTypeCast->keywordOnlyParamNames = std::move( methodKeywordOnlyNames );
				methodFuncTypeCast->keywordOnlyParamTypes = std::move( methodKeywordOnlyTypes );
				for( const std::string& genericName : methodFuncTypeCast->genericParameterNames ) {
					this->typeRegistry.unregisterType( genericName );
				}
				MethodInfo methodInformation;
				methodInformation.name = functionMethod.name;
				methodInformation.type = methodFunctionType;
				methodInformation.access = functionMethod.access;
				methodInformation.isVirtual = functionMethod.isVirtual || functionMethod.isAbstract;
				methodInformation.isOverride = functionMethod.isOverride;
				methodInformation.isStatic = functionMethod.isStatic;
				methodInformation.isFinal = functionMethod.isFinal;
				methodInformation.isNative = functionMethod.isNative;
				methodInformation.isProperty = functionMethod.isProperty;
				methodInformation.virtualTableIndex = -1;
				if( functionMethod.isOverride && classType->baseClass && classType->baseClass->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer baseClassType = std::static_pointer_cast<ClassType>( classType->baseClass );
					MethodInfo* baseMethodInformation = baseClassType->findMethod( functionMethod.name );
					if( baseMethodInformation && baseMethodInformation->isFinal ) {
						std::string finalMethodErrorMessage = fmt::format( "cannot override final method \"{}\" from class \"{}\"", functionMethod.name, baseClassType->name );
						this->diagnostic.error( functionMethod.source, finalMethodErrorMessage );
					}
				}
				FunctionTypeSharedPointer newFunctionType = std::dynamic_pointer_cast<FunctionType>( methodInformation.type );
				MethodInfo* existingMethodInformation = nullptr;
				for( MethodInfo& existingMethod : classType->methods ) {
					if( existingMethod.name != functionMethod.name ) {
						continue;
					}
					FunctionTypeSharedPointer existingFunctionType = std::dynamic_pointer_cast<FunctionType>( existingMethod.type );
					if( newFunctionType == nullptr || existingFunctionType == nullptr ) {
						existingMethodInformation = &existingMethod;
						break;
					}
					if( newFunctionType->parameterTypes.size() != existingFunctionType->parameterTypes.size() ) {
						continue;
					}
					bool paramTypesMatch = true;
					for( size_t paramIndex = 0; paramIndex < newFunctionType->parameterTypes.size(); paramIndex++ ) {
						if( newFunctionType->parameterTypes[paramIndex] && existingFunctionType->parameterTypes[paramIndex] &&
							newFunctionType->parameterTypes[paramIndex]->toString() != existingFunctionType->parameterTypes[paramIndex]->toString() ) {
							paramTypesMatch = false;
							break;
						}
					}
					if( paramTypesMatch ) {
						existingMethodInformation = &existingMethod;
						break;
					}
				}
				if( existingMethodInformation ) {
					*existingMethodInformation = methodInformation;
				}
				else {
					classType->methods.push_back( methodInformation );
				}
			}
			for( const std::pair<std::string, TypeSharedPointer>& savedGeneric : savedClassGenericsForStatic ) {
				this->typeRegistry.registerType( savedGeneric.first, savedGeneric.second );
			}
			std::vector<std::string> leakedTypes;
			for( const std::pair<const std::string, TypeSharedPointer>& entry : this->typeRegistry.getUserTypes() ) {
				if( typesBeforeClassMethods.count( entry.first ) == 0 ) {
					leakedTypes.push_back( entry.first );
				}
			}
			for( const std::string& leakedType : leakedTypes ) {
				this->typeRegistry.unregisterType( leakedType );
			}
		}
		if( classType->isReadonly ) {
			for( FieldInfo& finalField : classType->fields ) {
				finalField.isReadonly = true;
			}
		}
		this->buildVTable( classType );
		this->computeMemoryLayout( classType );
		for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : declaration.nestedDeclarations ) {
			this->analyzeDeclaration( nestedDeclaration );
		}
		bool inheritsDroper = false;
		std::function<void( const TypeSharedPointer& )> visitInterfacesForDroper = [&]( const TypeSharedPointer& currentType ) {
			if( currentType == nullptr || inheritsDroper || currentType->kind != Type::Kind::Interface ) {
				return;
			}
			InterfaceTypeSharedPointer currentInterface = std::static_pointer_cast<InterfaceType>( currentType );
			if( currentInterface->qualified == qualname::Droper || currentInterface->name == qualname::interfaces::droper::Name ) {
				inheritsDroper = true;
				return;
			}
			for( const TypeSharedPointer& parentType : currentInterface->parentInterfaces ) {
				visitInterfacesForDroper( parentType );
			}
		};
		for( TypeSharedPointer& interfaceType : classType->interfaces ) {
			this->validateInterfaceImplementation( classType, interfaceType, declaration.source );
			visitInterfacesForDroper( interfaceType );
		}
		ClassTypeSharedPointer droperAncestorType = std::static_pointer_cast<ClassType>( classType->baseClass );
		while( droperAncestorType != nullptr && inheritsDroper == false ) {
			inheritsDroper = droperAncestorType->implementsDroper;
			droperAncestorType = std::static_pointer_cast<ClassType>( droperAncestorType->baseClass );
		}
		classType->implementsDroper = inheritsDroper;
		this->popScope();
		for( const std::pair<std::string, TypeSharedPointer>& saved : savedClassGenericTypesForRestore ) {
			if( saved.second != nullptr ) {
				this->typeRegistry.registerType( saved.first, saved.second );
			}
			else {
				this->typeRegistry.unregisterType( saved.first );
			}
		}
		this->currentGenericParameterNames = savedCurrentGenericParams;
	}
	
	bool Analyzer::promotedFieldConflicts( const ClassTypeSharedPointer& classType, const std::string& fieldName ) {
		if( classType == nullptr ) {
			return false;
		}
		if( classType->findField( fieldName ) != nullptr ) {
			return true;
		}
		TypeSharedPointer ancestor = classType->baseClass;
		while( ancestor != nullptr && ancestor->kind == Type::Kind::Class ) {
			ClassTypeSharedPointer ancestorClass = std::static_pointer_cast<ClassType>( ancestor );
			if( ancestorClass->findField( fieldName ) != nullptr ) {
				return true;
			}
			ancestor = ancestorClass->baseClass;
		}
		return false;
	}
	
	void Analyzer::validateConstructorPromotion( ast::nodes::FunctionDeclaration& declaration ) {
		for( ast::nodes::FunctionParameterSharedPointer& parameter : declaration.parameters ) {
			if( parameter->isProperty == false ) {
				continue;
			}
			std::string promotionErrorMessage = fmt::format(
				"constructor promotion is not allowed in method \"{}\"; promotion is only allowed in constructor parameters",
				declaration.name
			);
			this->diagnostic.error( parameter->source, promotionErrorMessage );
		}
	}
	
	void Analyzer::validatePropertyDeclaration( ast::nodes::FunctionDeclaration& declaration ) {
		for( ast::nodes::FunctionParameterSharedPointer& parameter : declaration.parameters ) {
			if( parameter->isSelf ) {
				continue;
			}
			std::string propertyParameterErrorMessage = fmt::format(
				"property \"{}\" must not declare parameters; properties are accessed without parentheses",
				declaration.name
			);
			this->diagnostic.error( parameter->source, propertyParameterErrorMessage );
		}
	}
	
	void Analyzer::rejectPropertyAssignment( ast::nodes::MemberAccessExpression& expression ) {
		if( this->isAnalyzingAssignTarget_ == false ) {
			return;
		}
		std::string propertyAssignmentErrorMessage = fmt::format(
			"cannot assign to property \"{}\"; properties are read-only",
			expression.member
		);
		this->diagnostic.error( expression.source, propertyAssignmentErrorMessage );
	}
	
	bool Analyzer::rejectPropertyCall( const MethodInfo& methodInformation, const std::string& methodName, const lookup::SourceSharedPointer& source ) {
		if( methodInformation.isProperty == false ) {
			return false;
		}
		std::string propertyCallErrorMessage = fmt::format(
			"property \"{}\" cannot be called; access it without parentheses as \".{}\"",
			methodName, methodName
		);
		this->diagnostic.error( source, propertyCallErrorMessage );
		return true;
	}
	
	void Analyzer::collectConstructorInitializedFields( ast::nodes::FunctionDeclaration& constructor, std::unordered_set<std::string>& initializedFieldNames ) {
		for( ast::nodes::FunctionParameterSharedPointer& parameter : constructor.parameters ) {
			if( parameter->isProperty ) {
				initializedFieldNames.insert( parameter->name );
			}
		}
		std::vector<std::vector<ast::nodes::StatementSharedPointer>*> statementStack;
		statementStack.push_back( &constructor.body );
		while( statementStack.empty() == false ) {
			std::vector<ast::nodes::StatementSharedPointer>* currentStatements = statementStack.back();
			statementStack.pop_back();
			for( ast::nodes::StatementSharedPointer& bodyStatement : *currentStatements ) {
				if( bodyStatement == nullptr ) {
					continue;
				}
				if( bodyStatement->kind == ast::Node::Kind::AssignmentStatement ) {
					ast::nodes::AssignStatement& assignStatement = static_cast<ast::nodes::AssignStatement&>( *bodyStatement );
					if( assignStatement.target && assignStatement.target->kind == ast::Node::Kind::MemberAccessExpression ) {
						ast::nodes::MemberAccessExpression& memberExpression = static_cast<ast::nodes::MemberAccessExpression&>( *assignStatement.target );
						if( memberExpression.object && memberExpression.object->kind == ast::Node::Kind::SelfExpression ) {
							initializedFieldNames.insert( memberExpression.member );
						}
					}
				}
				else if( bodyStatement->kind == ast::Node::Kind::IfStatement ) {
					ast::nodes::IfStatement& ifStatement = static_cast<ast::nodes::IfStatement&>( *bodyStatement );
					statementStack.push_back( &ifStatement.thenBody );
					if( ifStatement.elseBody.empty() == false ) {
						statementStack.push_back( &ifStatement.elseBody );
					}
					for( std::pair<ast::nodes::ExpressionSharedPointer, std::vector<ast::nodes::StatementSharedPointer>>& elifBranch : ifStatement.elifBranches ) {
						statementStack.push_back( &elifBranch.second );
					}
				}
				else if( bodyStatement->kind == ast::Node::Kind::ForStatement ) {
					ast::nodes::ForStatement& forStatement = static_cast<ast::nodes::ForStatement&>( *bodyStatement );
					statementStack.push_back( &forStatement.body );
				}
				else if( bodyStatement->kind == ast::Node::Kind::WhileStatement ) {
					ast::nodes::WhileStatement& whileStatement = static_cast<ast::nodes::WhileStatement&>( *bodyStatement );
					statementStack.push_back( &whileStatement.body );
				}
				else if( bodyStatement->kind == ast::Node::Kind::TryCatchStatement ) {
					ast::nodes::TryCatchStatement& tryCatchStatement = static_cast<ast::nodes::TryCatchStatement&>( *bodyStatement );
					statementStack.push_back( &tryCatchStatement.tryBody );
					if( tryCatchStatement.finallyBody.empty() == false ) {
						statementStack.push_back( &tryCatchStatement.finallyBody );
					}
					for( ast::nodes::ExceptionClause& exceptionClause : tryCatchStatement.exceptionClauses ) {
						statementStack.push_back( &exceptionClause.body );
					}
				}
				else if( bodyStatement->kind == ast::Node::Kind::BlockStatement ) {
					ast::nodes::BlockStatement& blockStatement = static_cast<ast::nodes::BlockStatement&>( *bodyStatement );
					statementStack.push_back( &blockStatement.statements );
				}
				else if( bodyStatement->kind == ast::Node::Kind::UnsafeBlock ) {
					ast::nodes::UnsafeBlockStatement& unsafeBlockStatement = static_cast<ast::nodes::UnsafeBlockStatement&>( *bodyStatement );
					statementStack.push_back( &unsafeBlockStatement.body );
				}
				else if( bodyStatement->kind == ast::Node::Kind::MatchStatement ) {
					ast::nodes::MatchStatement& matchStatement = static_cast<ast::nodes::MatchStatement&>( *bodyStatement );
					for( ast::nodes::MatchArmNodeSharedPointer& matchArm : matchStatement.arms ) {
						statementStack.push_back( &matchArm->body );
					}
				}
			}
		}
	}
	
	void Analyzer::analyzeDeclaration( ast::nodes::DeclarationSharedPointer& declaration ) {
		if( declaration == nullptr ) {
			return;
		}
		std::unordered_map<std::string, std::unordered_set<std::string>> savedImportOrigins = this->currentImportOrigins_;
		std::string savedSourceFile = this->currentSourceFile_;
		if( declaration->source != nullptr ) {
			this->currentSourceFile_ = declaration->source->filename;
			std::unordered_map<std::string, ModuleImportScope>::iterator importScopeIterator =
				this->moduleImportScopes_.find( this->currentSourceFile_ );
			if( importScopeIterator != this->moduleImportScopes_.end() ) {
				this->currentImportOrigins_ = importScopeIterator->second.origins;
			}
			else {
				this->currentImportOrigins_.clear();
			}
		}
		switch( declaration->kind ) {
			case ast::Node::Kind::ClassDeclaration:
				this->analyzeClassDeclaration( static_cast<ast::nodes::ClassDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::EnumDeclaration:
				this->analyzeEnumDeclaration( static_cast<ast::nodes::EnumDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::ExternDeclaration:
				break;
			case ast::Node::Kind::FunctionDeclaration:
				this->analyzeFunctionDeclaration( static_cast<ast::nodes::FunctionDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::ImplementationDeclaration:
				this->analyzeImplementDeclaration( static_cast<ast::nodes::ImplementDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::InterfaceDeclaration:
				this->analyzeInterfaceDeclaration( static_cast<ast::nodes::InterfaceDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::StructDeclaration:
				this->analyzeStructDeclaration( static_cast<ast::nodes::StructDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::TraitDeclaration:
				this->analyzeTraitDeclaration( static_cast<ast::nodes::TraitDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::TypeAliasDeclaration:
				this->analyzeTypeAliasDeclaration( static_cast<ast::nodes::TypeAliasDeclaration&>( *declaration ) );
				break;
			case ast::Node::Kind::ConstantDeclaration: {
				ast::nodes::ConstantDeclaration& constDecl = static_cast<ast::nodes::ConstantDeclaration&>( *declaration );
				this->validateReservedMetadataName( constDecl.name, constDecl.source );
				TypeSharedPointer constType = constDecl.type ? this->resolveType( constDecl.type ) : nullptr;
				if( constDecl.initializer ) {
					this->analyzeExpression( constDecl.initializer );
				}
				if( constType ) {
					SymbolSharedPointer constSymbol = std::make_shared<Symbol>( constDecl.name, Symbol::Kind::Variable, constDecl.source, constType );
					constSymbol->isInitialized = true;
					if( constDecl.isGlobalVariable ) {
						constSymbol->isMutable = true;
					}
					this->currentScope->define( constDecl.name, constSymbol );
				}
				break;
			}
			default:
				break;
		}
		this->currentImportOrigins_ = savedImportOrigins;
		this->currentSourceFile_ = savedSourceFile;
	}
	
	void Analyzer::analyzeEnumDeclaration( ast::nodes::EnumDeclaration& declaration ) {
		this->validateReservedMetadataName( declaration.name, declaration.source );
		std::vector<TypeSharedPointer> enumTypes = collectTypesForDeclaration( this->typeRegistry, Type::Kind::Enum, declaration.name, declaration.source, &declaration );
		EnumTypeSharedPointer enumType = enumTypes.empty() ? nullptr : std::dynamic_pointer_cast<EnumType>( enumTypes.front() );
		if( enumType == nullptr ) {
			return;
		}
		std::unordered_set<std::string> savedCurrentGenericParams = this->currentGenericParameterNames;
		for( ast::nodes::GenericParameterSharedPointer& gp : declaration.genericParameters ) {
			this->currentGenericParameterNames.insert( gp->name );
		}
		if( declaration.backedType ) {
			enumType->backedType = this->resolveType( declaration.backedType );
		}
		if( declaration.baseClassType ) {
			TypeSharedPointer baseType = this->resolveType( declaration.baseClassType );
			if( baseType ) {
				enumType->baseClass = baseType;
			}
		}
		for( ast::nodes::TypeNodeSharedPointer& interfaceNode : declaration.interfaces ) {
			TypeSharedPointer interfaceType = this->resolveType( interfaceNode );
			if( interfaceType ) {
				enumType->interfaces.push_back( interfaceType );
			}
		}
		enumType->variants.clear();
		int64_t variantDiscriminant = 0;
		for( ast::nodes::EnumVariantSharedPointer& variant : declaration.variants ) {
			this->validateReservedMetadataName( variant->name, variant->source );
			EnumVariantInfo variantInformation;
			variantInformation.name = variant->name;
			int64_t explicitVariantValue = 0;
			if( variant->backedValue != nullptr && common::evaluateEnumBackedValue( variant->backedValue, explicitVariantValue ) ) {
				variantInformation.discriminant = explicitVariantValue;
			}
			else {
				variantInformation.discriminant = variantDiscriminant;
			}
			variantDiscriminant = variantInformation.discriminant + 1;
			for( ast::nodes::TypeNodeSharedPointer& associatedTypeNode : variant->associatedTypes ) {
				variantInformation.associatedTypes.push_back( this->resolveType( associatedTypeNode ) );
			}
			for( ast::nodes::DeclarationSharedPointer& methodNode : variant->methods ) {
				if( methodNode->kind != ast::Node::Kind::FunctionDeclaration ) {
					continue;
				}
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *methodNode );
				if( functionDeclaration.isAbstract ) {
					std::string abstractMethodErrorMessage = fmt::format( "enum variant method \"{}\" cannot be abstract", functionDeclaration.name );
					this->diagnostic.error( functionDeclaration.source, abstractMethodErrorMessage );
					continue;
				}
				std::vector<TypeSharedPointer> variantMethodParameterTypes;
				std::vector<std::string> variantMethodParameterNames;
				for( ast::nodes::FunctionParameterSharedPointer& variantParameter : functionDeclaration.parameters ) {
					if( variantParameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterResolvedType = this->resolveType( variantParameter->type );
					variantMethodParameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
					variantMethodParameterNames.push_back( variantParameter->name );
				}
				TypeSharedPointer variantMethodReturnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer variantMethodFunctionType = this->typeRegistry.makeFunction( variantMethodParameterTypes, variantMethodReturnType );
				FunctionTypeSharedPointer variantMethodFuncTypeCast = std::static_pointer_cast<FunctionType>( variantMethodFunctionType );
				variantMethodFuncTypeCast->parameterNames = std::move( variantMethodParameterNames );
				MethodInfo methodInformation;
				methodInformation.name = functionDeclaration.name;
				methodInformation.access = functionDeclaration.access;
				methodInformation.isVirtual = false;
				methodInformation.isOverride = false;
				methodInformation.isStatic = false;
				methodInformation.isFinal = false;
				methodInformation.isProperty = functionDeclaration.isProperty;
				methodInformation.virtualTableIndex = -1;
				methodInformation.type = variantMethodFunctionType;
				variantInformation.methods.push_back( methodInformation );
			}
			enumType->variants.push_back( variantInformation );
			SymbolSharedPointer variantSymbol = std::make_shared<Symbol>( variant->name, Symbol::Kind::EnumVariant, variant->source, enumType );
			std::string variantScopedName = fmt::format( "{}::{}", declaration.name, variant->name );
			this->currentScope->define( variantScopedName, variantSymbol );
		}
		for( ast::nodes::DeclarationSharedPointer& enumMethodNode : declaration.methods ) {
			if( enumMethodNode->kind != ast::Node::Kind::FunctionDeclaration ) {
				continue;
			}
			ast::nodes::FunctionDeclaration& enumFunctionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *enumMethodNode );
			if( enumFunctionDeclaration.isAbstract ) {
				std::string abstractEnumMethodErrorMessage = fmt::format( "enum method \"{}\" cannot be abstract", enumFunctionDeclaration.name );
				this->diagnostic.error( enumFunctionDeclaration.source, abstractEnumMethodErrorMessage );
				continue;
			}
			for( ast::nodes::FunctionParameterSharedPointer& enumParameter : enumFunctionDeclaration.parameters ) {
				if( enumParameter->isProperty ) {
					this->diagnostic.error(
						enumParameter->source,
						fmt::format( "constructor promotion is not allowed in enum method \"{}\"", enumFunctionDeclaration.name )
					);
				}
			}
			std::vector<TypeSharedPointer> enumMethodParameterTypes;
			std::vector<std::string> enumMethodParameterNames;
			for( ast::nodes::FunctionParameterSharedPointer& enumParameter : enumFunctionDeclaration.parameters ) {
				if( enumParameter->isSelf ) {
					continue;
				}
				TypeSharedPointer parameterResolvedType = this->resolveType( enumParameter->type );
				enumMethodParameterTypes.push_back( parameterResolvedType ? parameterResolvedType : this->typeRegistry.getError() );
				enumMethodParameterNames.push_back( enumParameter->name );
			}
			TypeSharedPointer enumMethodReturnType = enumFunctionDeclaration.returnType ? this->resolveType( enumFunctionDeclaration.returnType ) : this->typeRegistry.getVoid();
			TypeSharedPointer enumMethodFunctionType = this->typeRegistry.makeFunction( enumMethodParameterTypes, enumMethodReturnType );
			FunctionTypeSharedPointer enumMethodFuncTypeCast = std::static_pointer_cast<FunctionType>( enumMethodFunctionType );
			enumMethodFuncTypeCast->parameterNames = std::move( enumMethodParameterNames );
			MethodInfo enumMethodInformation;
			enumMethodInformation.name = enumFunctionDeclaration.name;
			enumMethodInformation.access = enumFunctionDeclaration.access;
			enumMethodInformation.isVirtual = false;
			enumMethodInformation.isOverride = false;
			enumMethodInformation.isStatic = false;
			enumMethodInformation.isFinal = false;
			enumMethodInformation.isProperty = enumFunctionDeclaration.isProperty;
			enumMethodInformation.virtualTableIndex = -1;
			enumMethodInformation.type = enumMethodFunctionType;
			enumType->methods.push_back( enumMethodInformation );
		}
		if( enumType->variants.empty() ) {
			for( size_t populatedDuplicateIndex = 1; populatedDuplicateIndex < enumTypes.size(); populatedDuplicateIndex++ ) {
				EnumTypeSharedPointer populatedDuplicate = std::dynamic_pointer_cast<EnumType>( enumTypes[populatedDuplicateIndex] );
				if( populatedDuplicate != nullptr && populatedDuplicate != enumType && populatedDuplicate->variants.empty() == false ) {
					enumType->variants = populatedDuplicate->variants;
					if( enumType->methods.empty() ) {
						enumType->methods = populatedDuplicate->methods;
					}
					if( enumType->package.empty() && populatedDuplicate->package.empty() == false ) {
						enumType->package = populatedDuplicate->package;
					}
					if( enumType->qualified.empty() && populatedDuplicate->qualified.empty() == false ) {
						enumType->qualified = populatedDuplicate->qualified;
					}
					if( enumType->backedType == nullptr ) {
						enumType->backedType = populatedDuplicate->backedType;
					}
					if( enumType->baseClass == nullptr ) {
						enumType->baseClass = populatedDuplicate->baseClass;
					}
					break;
				}
			}
		}
		for( size_t duplicateEnumIndex = 1; duplicateEnumIndex < enumTypes.size(); duplicateEnumIndex++ ) {
			EnumTypeSharedPointer duplicateEnum = std::dynamic_pointer_cast<EnumType>( enumTypes[duplicateEnumIndex] );
			if( duplicateEnum != nullptr && duplicateEnum != enumType ) {
				if( enumType->variants.empty() == false ) {
					duplicateEnum->variants = enumType->variants;
				}
				if( enumType->methods.empty() == false ) {
					duplicateEnum->methods = enumType->methods;
				}
				if( duplicateEnum->package.empty() ) {
					duplicateEnum->package = enumType->package;
				}
				if( duplicateEnum->qualified.empty() ) {
					duplicateEnum->qualified = enumType->qualified;
				}
				if( duplicateEnum->backedType == nullptr ) {
					duplicateEnum->backedType = enumType->backedType;
				}
				if( duplicateEnum->baseClass == nullptr ) {
					duplicateEnum->baseClass = enumType->baseClass;
				}
			}
		}
		this->pushScope( Scope::Kind::Class );
		this->currentScope->classType = enumType;
		for( ast::nodes::EnumVariantSharedPointer& variant : declaration.variants ) {
			if( variant == nullptr ) {
				continue;
			}
			for( ast::nodes::DeclarationSharedPointer& variantMethodNode : variant->methods ) {
				if( variantMethodNode != nullptr && variantMethodNode->kind == ast::Node::Kind::FunctionDeclaration ) {
					this->analyzeDeclaration( variantMethodNode );
				}
			}
		}
		for( ast::nodes::DeclarationSharedPointer& enumMethodNode : declaration.methods ) {
			if( enumMethodNode != nullptr && enumMethodNode->kind == ast::Node::Kind::FunctionDeclaration ) {
				this->analyzeDeclaration( enumMethodNode );
			}
		}
		this->popScope();
		for( EnumVariantInfo& variantInformation : enumType->variants ) {
			for( MethodInfo& variantMethodInformation : variantInformation.methods ) {
				bool hasEnumLevelMethod = false;
				for( MethodInfo& existingEnumMethod : enumType->methods ) {
					if( existingEnumMethod.name == variantMethodInformation.name ) {
						hasEnumLevelMethod = true;
						break;
					}
				}
				if( hasEnumLevelMethod == false ) {
					enumType->methods.push_back( variantMethodInformation );
				}
			}
		}
		this->currentGenericParameterNames = savedCurrentGenericParams;
	}
	
	TypeSharedPointer Analyzer::analyzeExpression( ast::nodes::ExpressionSharedPointer& expression ) {
		if( expression == nullptr ) {
			return this->typeRegistry.getError();
		}
		if( this->completionPosition != nullptr &&
			this->completionPosition->location->line == expression->source->location->line &&
			this->completionPosition->location->column >= expression->source->location->column ) {
			if( expression->kind == ast::Node::Kind::IdentifierExpression ) {
				ast::nodes::IdentifierExpression& identExpr = static_cast<ast::nodes::IdentifierExpression&>( *expression );
				this->collectScopeCompletions( identExpr.name, identExpr.source );
			}
		}
		TypeSharedPointer expressionType;
		switch( expression->kind ) {
			case ast::Node::Kind::ArrayExpression: {
				ast::nodes::ArrayExpression& arrayExpression = static_cast<ast::nodes::ArrayExpression&>( *expression );
				TypeSharedPointer inferredElementType;
				for( ast::nodes::ExpressionSharedPointer& element : arrayExpression.elements ) {
					TypeSharedPointer elementType = this->analyzeExpression( element );
					if( inferredElementType == nullptr && elementType != nullptr && elementType->isError() == false ) {
						inferredElementType = elementType;
					}
				}
				if( inferredElementType != nullptr ) {
					expressionType = this->monomorphizeGenericType( qualname::classes::arraylist::Name, { inferredElementType }, expression->source );
				}
				else {
					TypeSharedPointer arrayListType = this->typeRegistry.lookupType( qualname::classes::arraylist::Name );
					expressionType = arrayListType ? arrayListType : std::make_shared<Type>( Type::Kind::Class, qualname::classes::arraylist::Name );
				}
				break;
			}
			case ast::Node::Kind::AwaitExpression: {
				ast::nodes::AwaitExpression& awaitExpression = static_cast<ast::nodes::AwaitExpression&>( *expression );
				if( this->isInsideAsyncFunction == false ) {
					this->diagnostic.error( expression->source, "\"await\" can only be used inside an async function" );
				}
				TypeSharedPointer operandType = this->analyzeExpression( awaitExpression.operand );
				if( operandType && operandType->kind == Type::Kind::Future ) {
					expressionType = std::static_pointer_cast<FutureType>( operandType )->innerType;
				}
				else if( operandType ) {
					std::string awaitErrorMessage = fmt::format( "\"await\" requires a \"Future<T>\" operand, got \"{}\"", operandType->name );
					this->diagnostic.error( expression->source, awaitErrorMessage );
					expressionType = operandType;
				}
				else {
					expressionType = this->typeRegistry.getError();
				}
				break;
			}
			case ast::Node::Kind::BinaryExpression: {
				expressionType = this->analyzeBinaryExpression( static_cast<ast::nodes::BinaryExpression&>( *expression ) );
				break;
			}
			case ast::Node::Kind::BooleanLiteral: {
				TypeSharedPointer booleanClassType = this->typeRegistry.lookupType( qualname::classes::boolean::Name );
				expressionType = booleanClassType ? booleanClassType : this->typeRegistry.getBool();
				break;
			}
			case ast::Node::Kind::CallExpression: {
				expressionType = this->analyzeCallExpression( static_cast<ast::nodes::CallExpression&>( *expression ) );
				break;
			}
			case ast::Node::Kind::CastExpression: {
				ast::nodes::CastExpression& castExpression = static_cast<ast::nodes::CastExpression&>( *expression );
				this->analyzeExpression( castExpression.expression );
				expressionType = this->resolveType( castExpression.targetType );
				TypeSharedPointer castSourceType = castExpression.expression != nullptr ? castExpression.expression->semanticType : nullptr;
				if( expressionType != nullptr && castSourceType != nullptr &&
					expressionType->isError() == false && castSourceType->isError() == false ) {
					bool targetIsCallable = ( expressionType->kind == Type::Kind::Callable );
					bool sourceIsCallable = ( castSourceType->kind == Type::Kind::Callable );
					bool targetIsFunction = ( expressionType->kind == Type::Kind::Function );
					bool sourceIsNone = ( castSourceType->kind == Type::Kind::None );
					bool sourceIsLambda = ( castExpression.expression->kind == ast::Node::Kind::LambdaExpression );
					bool sourceIsFunctionSymbol = false;
					if( castExpression.expression->kind == ast::Node::Kind::IdentifierExpression ) {
						ast::nodes::IdentifierExpression& castIdentifier = static_cast<ast::nodes::IdentifierExpression&>( *castExpression.expression );
						if( castIdentifier.resolvedSymbol != nullptr &&
							castIdentifier.resolvedSymbol->kind == Symbol::Kind::Function &&
							castIdentifier.resolvedSymbol->typeref != nullptr &&
							castIdentifier.resolvedSymbol->typeref->kind == Type::Kind::Function &&
							std::static_pointer_cast<FunctionType>( castIdentifier.resolvedSymbol->typeref )->isExtern == false ) {
							sourceIsFunctionSymbol = true;
						}
					}
					bool callableNarrowingAllowed = false;
					if( targetIsCallable && sourceIsCallable == false ) {
						callableNarrowingAllowed = this->isCallableNarrowingCompatible( castSourceType, expressionType );
					}
					if( targetIsCallable && sourceIsCallable == false && sourceIsNone == false &&
						sourceIsLambda == false && sourceIsFunctionSymbol == false && callableNarrowingAllowed == false ) {
						std::string callableCastErrorMessage = fmt::format( "cannot cast value of type \"{}\" to Callable \"{}\": only compile-time function symbols, lambdas, method references, and None can convert to Callable", castSourceType->toString(), expressionType->toString() );
						this->diagnostic.error( castExpression.source, callableCastErrorMessage );
					}
					else if( sourceIsCallable && targetIsFunction ) {
						std::string functionCastErrorMessage = fmt::format( "cannot cast Callable \"{}\" to function type \"{}\": a closure cell is not a raw function pointer", castSourceType->toString(), expressionType->toString() );
						this->diagnostic.error( castExpression.source, functionCastErrorMessage );
					}
				}
				break;
			}
			case ast::Node::Kind::CharLiteral: {
				TypeSharedPointer characterClassType = this->typeRegistry.lookupType( qualname::classes::Char::Name );
				expressionType = characterClassType ? characterClassType : this->typeRegistry.getChar();
				break;
			}
			case ast::Node::Kind::ComprehensionExpression: {
				ast::nodes::ComprehensionExpression& comprehensionExpression = static_cast<ast::nodes::ComprehensionExpression&>( *expression );
				this->pushScope( Scope::Kind::Block );
				TypeSharedPointer iterableType = this->analyzeExpression( comprehensionExpression.iterable );
				TypeSharedPointer variableType;
				if( comprehensionExpression.variableType ) {
					variableType = this->resolveType( comprehensionExpression.variableType );
				}
				else if( iterableType ) {
					if( iterableType->kind == Type::Kind::Array ) {
						variableType = std::static_pointer_cast<ArrayType>( iterableType )->elementType;
					}
					else if( iterableType->kind == Type::Kind::String ) {
						variableType = this->typeRegistry.getChar();
					}
					else if( iterableType->kind == Type::Kind::Generator ) {
						variableType = std::static_pointer_cast<GeneratorType>( iterableType )->yieldType;
					}
					else {
						variableType = this->typeRegistry.getInteger64();
					}
				}
				else {
					variableType = this->typeRegistry.getError();
				}
				SymbolSharedPointer loopSymbol = std::make_shared<Symbol>( comprehensionExpression.variable, Symbol::Kind::Variable, comprehensionExpression.source, variableType );
				loopSymbol->isInitialized = true;
				this->currentScope->define( comprehensionExpression.variable, loopSymbol );
				TypeSharedPointer bodyType = this->analyzeExpression( comprehensionExpression.bodyExpression );
				if( comprehensionExpression.condition ) {
					TypeSharedPointer conditionType = this->analyzeExpression( comprehensionExpression.condition );
					if( conditionType && conditionType->isBool() == false && conditionType->isError() == false ) {
						this->diagnostic.error( comprehensionExpression.condition->source, "comprehension condition must be boolean" );
					}
				}
				if( comprehensionExpression.keyExpression ) {
					this->analyzeExpression( comprehensionExpression.keyExpression );
				}
				this->popScope();
				switch( comprehensionExpression.comprehensionKind ) {
					case ast::nodes::ComprehensionExpression::ComprehensionKind::Map: {
						TypeSharedPointer keyExprType = comprehensionExpression.keyExpression ? comprehensionExpression.keyExpression->semanticType : nullptr;
						if( keyExprType != nullptr && bodyType != nullptr && keyExprType->isError() == false && bodyType->isError() == false ) {
							expressionType = this->monomorphizeGenericType( qualname::classes::hashmap::Name, { keyExprType, bodyType }, expression->source );
						}
						else {
							TypeSharedPointer hashMapType = this->typeRegistry.lookupType( qualname::classes::hashmap::Name );
							expressionType = hashMapType ? hashMapType : std::make_shared<Type>( Type::Kind::Class, qualname::classes::hashmap::Name );
						}
						break;
					}
					case ast::nodes::ComprehensionExpression::ComprehensionKind::Set: {
						if( bodyType != nullptr && bodyType->isError() == false ) {
							expressionType = this->monomorphizeGenericType( qualname::classes::hashset::Name, { bodyType }, expression->source );
						}
						else {
							TypeSharedPointer hashSetType = this->typeRegistry.lookupType( qualname::classes::hashset::Name );
							expressionType = hashSetType ? hashSetType : std::make_shared<Type>( Type::Kind::Class, qualname::classes::hashset::Name );
						}
						break;
					}
					default: {
						if( bodyType != nullptr && bodyType->isError() == false ) {
							expressionType = this->monomorphizeGenericType( qualname::classes::arraylist::Name, { bodyType }, expression->source );
						}
						else {
							TypeSharedPointer arrayListType = this->typeRegistry.lookupType( qualname::classes::arraylist::Name );
							expressionType = arrayListType ? arrayListType : std::make_shared<Type>( Type::Kind::Class, qualname::classes::arraylist::Name );
						}
						break;
					}
				}
				break;
			}
			case ast::Node::Kind::TupleExpression: {
				ast::nodes::TupleExpression& tupleExpression = static_cast<ast::nodes::TupleExpression&>( *expression );
				TypeSharedPointer inferredElementType;
				for( ast::nodes::ExpressionSharedPointer& element : tupleExpression.elements ) {
					TypeSharedPointer elementType = this->analyzeExpression( element );
					if( inferredElementType == nullptr && elementType != nullptr && elementType->isError() == false ) {
						inferredElementType = elementType;
					}
				}
				if( inferredElementType != nullptr ) {
					expressionType = this->monomorphizeGenericType( qualname::classes::tuple::Name, { inferredElementType }, expression->source );
				}
				else {
					TypeSharedPointer tupleClassType = this->typeRegistry.lookupType( qualname::classes::tuple::Name );
					expressionType = tupleClassType ? tupleClassType : std::make_shared<Type>( Type::Kind::Class, qualname::classes::tuple::Name );
				}
				break;
			}
			case ast::Node::Kind::MapLiteralExpression: {
				ast::nodes::MapLiteralExpression& mapLiteral = static_cast<ast::nodes::MapLiteralExpression&>( *expression );
				TypeSharedPointer keyType;
				TypeSharedPointer valueType;
				TypeSharedPointer hintedValueType;
				if( this->expectedTypeHint != nullptr && this->expectedTypeHint->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer hintedClassType = std::dynamic_pointer_cast<ClassType>( this->expectedTypeHint );
					if( hintedClassType != nullptr && hintedClassType->typeSubstitutions.count( "V" ) > 0 ) {
						hintedValueType = hintedClassType->typeSubstitutions.at( "V" );
					}
				}
				for( std::pair<ast::nodes::ExpressionSharedPointer, ast::nodes::ExpressionSharedPointer>& entry : mapLiteral.entries ) {
					TypeSharedPointer entryKeyType = this->analyzeExpression( entry.first );
					TypeSharedPointer entryValueType = this->analyzeExpression( entry.second );
					if( valueType == nullptr && hintedValueType != nullptr && entryValueType != nullptr &&
						this->isCallableSymbolAssignable( hintedValueType, entry.second, entryValueType ) ) {
						entryValueType = hintedValueType;
					}
					if( keyType == nullptr && entryKeyType != nullptr && entryKeyType->isError() == false ) {
						keyType = entryKeyType;
					}
					if( valueType == nullptr && entryValueType != nullptr && entryValueType->isError() == false ) {
						valueType = entryValueType;
					}
				}
				if( keyType != nullptr && valueType != nullptr ) {
					expressionType = this->monomorphizeGenericType( qualname::classes::hashmap::Name, { keyType, valueType }, expression->source );
				}
				else {
					TypeSharedPointer hashMapType = this->typeRegistry.lookupType( qualname::classes::hashmap::Name );
					expressionType = hashMapType ? hashMapType : std::make_shared<Type>( Type::Kind::Class, qualname::classes::hashmap::Name );
				}
				break;
			}
			case ast::Node::Kind::SetLiteralExpression: {
				ast::nodes::SetLiteralExpression& setLiteral = static_cast<ast::nodes::SetLiteralExpression&>( *expression );
				TypeSharedPointer inferredElementType;
				for( ast::nodes::ExpressionSharedPointer& element : setLiteral.elements ) {
					TypeSharedPointer elementType = this->analyzeExpression( element );
					if( inferredElementType == nullptr && elementType != nullptr && elementType->isError() == false ) {
						inferredElementType = elementType;
					}
				}
				if( inferredElementType != nullptr ) {
					expressionType = this->monomorphizeGenericType( qualname::classes::hashset::Name, { inferredElementType }, expression->source );
				}
				else {
					TypeSharedPointer hashSetType = this->typeRegistry.lookupType( qualname::classes::hashset::Name );
					expressionType = hashSetType ? hashSetType : std::make_shared<Type>( Type::Kind::Class, qualname::classes::hashset::Name );
				}
				break;
			}
			case ast::Node::Kind::ConstructExpression: {
				ast::nodes::ConstructExpression& constructExpression = static_cast<ast::nodes::ConstructExpression&>( *expression );
				expressionType = this->resolveType( constructExpression.type );
				for( std::pair<std::string,ast::nodes::ExpressionSharedPointer>& field : constructExpression.fields ) {
					if( field.second ) {
						this->analyzeExpression( field.second );
					}
				}
				if( expressionType == nullptr ) {
					expressionType = this->typeRegistry.getError();
				}
				else if( expressionType->kind == Type::Kind::Interface || expressionType->kind == Type::Kind::Trait ) {
					std::string errorMessage = fmt::format( "cannot instantiate {} \"{}\"", expressionType->kind == Type::Kind::Interface ? "interface" : "trait", expressionType->name );
					this->diagnostic.error( constructExpression.source, errorMessage );
					expressionType = this->typeRegistry.getError();
				}
				else if( expressionType->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( expressionType );
					if( classType->isAbstract ) {
						std::string errorMessage = fmt::format( "cannot instantiate abstract class \"{}\"", expressionType->name );
						this->diagnostic.error( constructExpression.source, errorMessage );
						expressionType = this->typeRegistry.getError();
					}
				}
				break;
			}
			case ast::Node::Kind::FloatLiteral: {
				TypeSharedPointer floatClassType = this->typeRegistry.lookupType( qualname::classes::f64::Name );
				expressionType = floatClassType ? floatClassType : this->typeRegistry.getFloat64();
				break;
			}
			case ast::Node::Kind::IdentifierExpression: {
				expressionType = this->analyzeIdentifierExpression( static_cast<ast::nodes::IdentifierExpression&>( *expression ) );
				break;
			}
			case ast::Node::Kind::IndexExpression: {
				expressionType = this->analyzeIndexExpression( static_cast<ast::nodes::IndexExpression&>( *expression ) );
				break;
			}
			case ast::Node::Kind::InstanceofExpression: {
				ast::nodes::InstanceofExpression& instanceOfExpression = static_cast<ast::nodes::InstanceofExpression&>( *expression );
				this->analyzeExpression( instanceOfExpression.object );
				this->resolveType( instanceOfExpression.targetType );
				expressionType = this->typeRegistry.getBool();
				break;
			}
			case ast::Node::Kind::IntegerLiteral: {
				TypeSharedPointer integerClassType = this->typeRegistry.lookupType( qualname::classes::i64::Name );
				expressionType = integerClassType ? integerClassType : this->typeRegistry.getInteger64();
				break;
			}
			case ast::Node::Kind::LambdaExpression: {
				ast::nodes::LambdaExpression& lambdaExpression = static_cast<ast::nodes::LambdaExpression&>( *expression );
				this->pushScope( Scope::Kind::Function );
				std::vector<TypeSharedPointer> parameterTypes;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : lambdaExpression.parameters ) {
					TypeSharedPointer parameterType = parameter->type ? this->resolveType( parameter->type ) : this->typeRegistry.getError();
					parameterTypes.push_back( parameterType );
					SymbolSharedPointer parameterSymbol = std::make_shared<Symbol>( parameter->name, Symbol::Kind::Variable, parameter->source, parameterType );
					parameterSymbol->isInitialized = true;
					this->currentScope->define( parameter->name, parameterSymbol );
				}
				TypeSharedPointer returnType = lambdaExpression.returnType ? this->resolveType( lambdaExpression.returnType ) : TypeSharedPointer( nullptr );
				if( returnType == nullptr && lambdaExpression.body.empty() == false ) {
					if( lambdaExpression.body[0] && lambdaExpression.body[0]->kind == ast::Node::Kind::ReturnStatement ) {
						ast::nodes::ReturnStatement& returnStatement = static_cast<ast::nodes::ReturnStatement&>( *lambdaExpression.body[0] );
						if( returnStatement.value ) {
							returnType = this->analyzeExpression( returnStatement.value );
						}
					}
				}
				if( returnType == nullptr ) {
					returnType = this->typeRegistry.getVoid();
				}
				this->popScope();
				expressionType = this->typeRegistry.makeFunction( parameterTypes, returnType );
				break;
			}
			case ast::Node::Kind::MatchExpression: {
				ast::nodes::MatchExpression& matchExpression = static_cast<ast::nodes::MatchExpression&>( *expression );
				this->analyzeExpression( matchExpression.subject );
				TypeSharedPointer commonResultType;
				for( size_t patternIndex = 0; patternIndex < matchExpression.patterns.size(); patternIndex++ ) {
					this->analyzeExpression( matchExpression.patterns[patternIndex] );
					TypeSharedPointer patternValueType = this->analyzeExpression( matchExpression.values[patternIndex] );
					if( commonResultType == nullptr && patternValueType ) {
						commonResultType = patternValueType;
					}
				}
				if( matchExpression.defaultValue ) {
					TypeSharedPointer defaultValueType = this->analyzeExpression( matchExpression.defaultValue );
					if( commonResultType == nullptr && defaultValueType ) {
						commonResultType = defaultValueType;
					}
				}
				expressionType = commonResultType ? commonResultType : this->typeRegistry.getError();
				break;
			}
			case ast::Node::Kind::MemberAccessExpression: {
				expressionType = this->analyzeMemberAccessExpression( static_cast<ast::nodes::MemberAccessExpression&>( *expression ) );
				break;
			}
			case ast::Node::Kind::MethodCallExpression: {
				expressionType = this->analyzeMethodCallExpression( static_cast<ast::nodes::MethodCallExpression&>( *expression ) );
				break;
			}
			case ast::Node::Kind::NoneLiteral: {
				expressionType = this->typeRegistry.getNone();
				break;
			}
			case ast::Node::Kind::RangeExpression: {
				ast::nodes::RangeExpression& rangeExpression = static_cast<ast::nodes::RangeExpression&>( *expression );
				this->analyzeExpression( rangeExpression.start );
				this->analyzeExpression( rangeExpression.end );
				expressionType = this->typeRegistry.makeArray( this->typeRegistry.getInteger64() );
				break;
			}
			case ast::Node::Kind::SelfExpression: {
				ScopeSharedPointer currentSearchingScope = this->currentScope;
				while( currentSearchingScope ) {
					if( currentSearchingScope->classType ) {
						expressionType = currentSearchingScope->classType;
						break;
					}
					currentSearchingScope = currentSearchingScope->parent();
				}
				if( expressionType == nullptr ) {
					this->diagnostic.error( expression->source, "\"self\" used outside of class context" );
					expressionType = this->typeRegistry.getError();
				}
				break;
			}
			case ast::Node::Kind::ParentExpression: {
				ScopeSharedPointer currentSearchingScope = this->currentScope;
				ClassTypeSharedPointer currentClassType = nullptr;
				while( currentSearchingScope ) {
					if( currentSearchingScope->classType ) {
						currentClassType = std::static_pointer_cast<semantic::ClassType>( currentSearchingScope->classType );
						break;
					}
					currentSearchingScope = currentSearchingScope->parent();
				}
				if( currentClassType == nullptr ) {
					this->diagnostic.error( expression->source, "\"parent\" used outside of class context" );
					expressionType = this->typeRegistry.getError();
				}
				else if( currentClassType->baseClass == nullptr ) {
					this->diagnostic.error( expression->source, "\"parent\" used in class with no base class" );
					expressionType = this->typeRegistry.getError();
				}
				else {
					expressionType = currentClassType->baseClass;
				}
				break;
			}
			case ast::Node::Kind::RegexLiteral: {
				ast::nodes::RegexLiteralExpression& regexLiteral = static_cast<ast::nodes::RegexLiteralExpression&>( *expression );
				validateRegexLiteralPattern( regexLiteral.pattern, regexLiteral.flags, expression->source, this->diagnostic );
				TypeSharedPointer regexpClassType = this->typeRegistry.lookupType( qualname::classes::regexp::Qualified );
				if( regexpClassType == nullptr ) {
					regexpClassType = this->typeRegistry.lookupType( qualname::classes::regexp::Name );
				}
				if( regexpClassType == nullptr ) {
					this->diagnostic.error( expression->source, "regex literal requires type \"uranite.regexp.regexp.RegExp\"; import it with \"from uranite.regexp.regexp import RegExp\"" );
					expressionType = this->typeRegistry.getError();
				}
				else {
					expressionType = regexpClassType;
				}
				break;
			}
			case ast::Node::Kind::StringLiteral: {
				TypeSharedPointer stringClassType = this->typeRegistry.lookupType( qualname::classes::string::Name );
				expressionType = stringClassType ? stringClassType : this->typeRegistry.getString();
				break;
			}
			case ast::Node::Kind::SubclassofExpression: {
				ast::nodes::SubclassofExpression& subclassOfExpression = static_cast<ast::nodes::SubclassofExpression&>( *expression );
				this->resolveType( subclassOfExpression.sourceType );
				this->resolveType( subclassOfExpression.targetType );
				expressionType = this->typeRegistry.getBool();
				break;
			}
			case ast::Node::Kind::TypeReferenceExpression: {
				ast::nodes::TypeReferenceExpression& typeReferenceExpression = static_cast<ast::nodes::TypeReferenceExpression&>( *expression );
				TypeSharedPointer resolvedReferenceType = this->typeRegistry.lookupType( typeReferenceExpression.typeName );
				if( resolvedReferenceType ) {
					expressionType = this->typeRegistry.makeMeta( resolvedReferenceType );
				}
				else {
					std::string unknownTypeErrorMessage = fmt::format( "unknown type \"{}\"", typeReferenceExpression.typeName );
					this->diagnostic.error( expression->source, unknownTypeErrorMessage );
					expressionType = this->typeRegistry.getError();
				}
				break;
			}
			case ast::Node::Kind::UnaryExpression: {
				expressionType = this->analyzeUnaryExpression( static_cast<ast::nodes::UnaryExpression&>( *expression ) );
				break;
			}
			case ast::Node::Kind::YieldExpression: {
				ast::nodes::YieldExpression& yieldExpression = static_cast<ast::nodes::YieldExpression&>( *expression );
				expressionType = yieldExpression.value ? this->analyzeExpression( yieldExpression.value ) : this->typeRegistry.getVoid();
				break;
			}
			default: {
				expressionType = this->typeRegistry.getError();
				break;
			}
		}
		expression->semanticType = expressionType;
		return expressionType;
	}
	
	void Analyzer::analyzeForStatement( ast::nodes::ForStatement& statement ) {
		this->pushScope( Scope::Kind::Loop );
		if( statement.isCStyle ) {
			TypeSharedPointer variableType = this->typeRegistry.getInteger64();
			if( statement.variableType ) {
				variableType = this->resolveType( statement.variableType );
			}
			SymbolSharedPointer variableSymbol = std::make_shared<Symbol>( statement.variable, Symbol::Kind::Variable, statement.source, variableType );
			variableSymbol->isInitialized = true;
			variableSymbol->isMutable = true;
			this->currentScope->define( statement.variable, variableSymbol );
			if( statement.initializer ) {
				this->analyzeExpression( statement.initializer );
			}
			if( statement.condition ) {
				TypeSharedPointer conditionType = this->analyzeExpression( statement.condition );
				if( conditionType && conditionType->isBool() == false && conditionType->kind != Type::Kind::Optional && conditionType->isError() == false ) {
					this->diagnostic.error( statement.condition->source, "for condition must be of type \"bool\"" );
				}
			}
			if( statement.update ) {
				this->analyzeStatement( statement.update );
			}
		}
		else {
			TypeSharedPointer iterableType = this->analyzeExpression( statement.iterable );
			bool isRangeExpression = statement.iterable && statement.iterable->kind == ast::Node::Kind::RangeExpression;
			std::function<bool(const TypeSharedPointer&, std::unordered_set<std::string>&)> isIteratorOrIterable;
			isIteratorOrIterable = [&isIteratorOrIterable]( const TypeSharedPointer& iface, std::unordered_set<std::string>& visited ) -> bool {
				if( iface == nullptr ) {
					return false;
				}
				if( qualname::startsWith( iface->qualified, qualname::Iterator ) ||
					qualname::startsWith( iface->qualified, qualname::Iterable ) ||
					iface->name == qualname::interfaces::iterator::Name || iface->name.substr( 0, 9 ) == "Iterator<" ||
					iface->name == qualname::interfaces::iterable::Name || iface->name.substr( 0, 9 ) == "Iterable<" ) {
					return true;
				}
				if( iface->kind == Type::Kind::Interface ) {
					InterfaceTypeSharedPointer ifaceType = std::static_pointer_cast<InterfaceType>( iface );
					std::string key = ifaceType->qualified.empty() ? ifaceType->name : ifaceType->qualified;
					if( visited.count( key ) > 0 ) {
						return false;
					}
					visited.insert( key );
					for( TypeSharedPointer& parentInterface : ifaceType->parentInterfaces ) {
						if( isIteratorOrIterable( parentInterface, visited ) ) {
							return true;
						}
					}
				}
				return false;
			};
			std::function<TypeSharedPointer(const TypeSharedPointer&)> hasIteratorInterface = [this, &isIteratorOrIterable]( const TypeSharedPointer& targetType ) -> TypeSharedPointer {
				if( targetType->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( targetType );
					bool implementsIterator = false;
					std::unordered_set<std::string> visited;
					for( TypeSharedPointer& interfaceType : classType->interfaces ) {
						if( isIteratorOrIterable( interfaceType, visited ) ) {
							implementsIterator = true;
							break;
						}
					}
					if( implementsIterator == false ) {
						return TypeSharedPointer( nullptr );
					}
					MethodInfo* nextMethod = classType->findMethod( qualname::interfaces::iterator::methods::Next );
					if( nextMethod && nextMethod->type && nextMethod->type->kind == Type::Kind::Function ) {
						return std::static_pointer_cast<FunctionType>( nextMethod->type )->returnType;
					}
					MethodInfo* iteratorMethod = classType->findMethod( qualname::interfaces::iterable::methods::Iterator );
					if( iteratorMethod && iteratorMethod->type && iteratorMethod->type->kind == Type::Kind::Function ) {
						TypeSharedPointer iteratorReturnType = std::static_pointer_cast<FunctionType>( iteratorMethod->type )->returnType;
						if( iteratorReturnType ) {
							MethodInfo* iteratorNextMethod = nullptr;
							if( iteratorReturnType->kind == Type::Kind::Class ) {
								iteratorNextMethod = std::static_pointer_cast<ClassType>( iteratorReturnType )->findMethod( qualname::interfaces::iterator::methods::Next );
							}
							else if( iteratorReturnType->kind == Type::Kind::Interface ) {
								iteratorNextMethod = std::static_pointer_cast<InterfaceType>( iteratorReturnType )->findMethod( qualname::interfaces::iterator::methods::Next );
							}
							if( iteratorNextMethod && iteratorNextMethod->type && iteratorNextMethod->type->kind == Type::Kind::Function ) {
								return std::static_pointer_cast<FunctionType>( iteratorNextMethod->type )->returnType;
							}
						}
					}
				}
				else if( targetType->kind == Type::Kind::Interface ) {
					InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( targetType );
					std::unordered_set<std::string> visited;
					if( isIteratorOrIterable( targetType, visited ) == false ) {
						return TypeSharedPointer( nullptr );
					}
					MethodInfo* nextMethod = interfaceType->findMethod( qualname::interfaces::iterator::methods::Next );
					if( nextMethod && nextMethod->type && nextMethod->type->kind == Type::Kind::Function ) {
						return std::static_pointer_cast<FunctionType>( nextMethod->type )->returnType;
					}
					MethodInfo* iteratorMethod = interfaceType->findMethod( qualname::interfaces::iterable::methods::Iterator );
					if( iteratorMethod && iteratorMethod->type && iteratorMethod->type->kind == Type::Kind::Function ) {
						TypeSharedPointer iteratorReturnType = std::static_pointer_cast<FunctionType>( iteratorMethod->type )->returnType;
						if( iteratorReturnType ) {
							MethodInfo* iteratorNextMethod = nullptr;
							if( iteratorReturnType->kind == Type::Kind::Class ) {
								iteratorNextMethod = std::static_pointer_cast<ClassType>( iteratorReturnType )->findMethod( qualname::interfaces::iterator::methods::Next );
							}
							else if( iteratorReturnType->kind == Type::Kind::Interface ) {
								iteratorNextMethod = std::static_pointer_cast<InterfaceType>( iteratorReturnType )->findMethod( qualname::interfaces::iterator::methods::Next );
							}
							if( iteratorNextMethod && iteratorNextMethod->type && iteratorNextMethod->type->kind == Type::Kind::Function ) {
								return std::static_pointer_cast<FunctionType>( iteratorNextMethod->type )->returnType;
							}
						}
					}
				}
				return TypeSharedPointer( nullptr );
			};
			TypeSharedPointer variableType = this->typeRegistry.getError();
			if( statement.variableType ) {
				variableType = this->resolveType( statement.variableType );
				if( iterableType && isRangeExpression == false &&
					iterableType->kind != Type::Kind::Array &&
					( iterableType->kind != Type::Kind::String && iterableType->qualified != qualname::String ) &&
					iterableType->kind != Type::Kind::Generator &&
					hasIteratorInterface( iterableType ) == nullptr &&
					iterableType->isError() == false ) {
					if( iterableType->kind == Type::Kind::Class ) {
						std::string classNotIterableErrorMessage = fmt::format( "type \"{}\" is not iterable; class must implement Iterator or Iterable interface", iterableType->toString() );
						this->diagnostic.error( statement.iterable->source, classNotIterableErrorMessage );
					}
					else {
						std::string genericNotIterableErrorMessage = fmt::format( "type \"{}\" is not iterable", iterableType->toString() );
						this->diagnostic.error( statement.iterable->source, genericNotIterableErrorMessage );
					}
				}
			}
			else if( iterableType ) {
				if( isRangeExpression ) {
					variableType = this->typeRegistry.getInteger64();
				}
				else if( iterableType->kind == Type::Kind::Array ) {
					variableType = std::static_pointer_cast<ArrayType>( iterableType )->elementType;
				}
				else if( iterableType->kind == Type::Kind::String || iterableType->qualified == qualname::String ) {
					variableType = this->typeRegistry.getChar();
				}
				else if( iterableType->kind == Type::Kind::Generator ) {
					variableType = std::static_pointer_cast<GeneratorType>( iterableType )->yieldType;
				}
				else {
					TypeSharedPointer nextReturnType = hasIteratorInterface( iterableType );
					if( nextReturnType ) {
						if( nextReturnType->kind == Type::Kind::Optional ) {
							variableType = std::static_pointer_cast<OptionalType>( nextReturnType )->inner;
						}
						else {
							variableType = nextReturnType;
						}
					}
					else {
						if( iterableType->kind == Type::Kind::Class ) {
							std::string classInterfaceMissingErrorMessage = fmt::format( "type \"{}\" is not iterable; class must implement Iterator or Iterable interface", iterableType->toString() );
							this->diagnostic.error( statement.iterable->source, classInterfaceMissingErrorMessage );
						}
						else {
							std::string typeNotIterableErrorMessage = fmt::format( "type \"{}\" is not iterable", iterableType->toString() );
							this->diagnostic.error( statement.iterable->source, typeNotIterableErrorMessage );
						}
						variableType = this->typeRegistry.getError();
					}
				}
			}
			TypeSharedPointer pairValueType = nullptr;
			if( statement.variable2.empty() == false && variableType != nullptr &&
				variableType->kind == Type::Kind::Struct ) {
				StructTypeSharedPointer pairStructType = std::static_pointer_cast<StructType>( variableType );
				std::string structBaseName = pairStructType->name;
				size_t angleBracketPosition = structBaseName.find( '<' );
				if( angleBracketPosition != std::string::npos ) {
					structBaseName = structBaseName.substr( 0, angleBracketPosition );
				}
				if( structBaseName == qualname::classes::pair::Name ) {
					FieldInfo* keyField = pairStructType->findField( qualname::fields::Key );
					FieldInfo* valueField = pairStructType->findField( qualname::fields::Value );
					if( keyField != nullptr && valueField != nullptr &&
						keyField->type != nullptr && valueField->type != nullptr ) {
						TypeSharedPointer resolvedKeyType = keyField->type;
						TypeSharedPointer resolvedValueType = valueField->type;
						if( iterableType != nullptr && iterableType->kind == Type::Kind::Class ) {
							ClassTypeSharedPointer iterableClassType = std::static_pointer_cast<ClassType>( iterableType );
							if( resolvedKeyType->kind == Type::Kind::GenericParameter ) {
								std::unordered_map<std::string,TypeSharedPointer>::iterator substitution =
									iterableClassType->typeSubstitutions.find( resolvedKeyType->name );
								if( substitution != iterableClassType->typeSubstitutions.end() ) {
									resolvedKeyType = substitution->second;
								}
							}
							if( resolvedValueType->kind == Type::Kind::GenericParameter ) {
								std::unordered_map<std::string,TypeSharedPointer>::iterator substitution =
									iterableClassType->typeSubstitutions.find( resolvedValueType->name );
								if( substitution != iterableClassType->typeSubstitutions.end() ) {
									resolvedValueType = substitution->second;
								}
							}
						}
						variableType = resolvedKeyType;
						pairValueType = resolvedValueType;
					}
					else if( pairStructType->genericParameters.size() >= 2 ) {
						variableType = pairStructType->genericParameters[0];
						pairValueType = pairStructType->genericParameters[1];
					}
				}
			}
			SymbolSharedPointer variableSymbol = std::make_shared<Symbol>( statement.variable, Symbol::Kind::Variable, statement.source, variableType );
			variableSymbol->isInitialized = true;
			this->currentScope->define( statement.variable, variableSymbol );
			if( statement.variable2.empty() == false ) {
				TypeSharedPointer secondaryVariableType = this->typeRegistry.getInteger64();
				if( pairValueType != nullptr ) {
					secondaryVariableType = pairValueType;
				}
				else if( statement.variableType2 ) {
					secondaryVariableType = this->resolveType( statement.variableType2 );
				}
				else if( iterableType && iterableType->kind == Type::Kind::Array ) {
					secondaryVariableType = variableType;
				}
				SymbolSharedPointer secondaryVariableSymbol = std::make_shared<Symbol>( statement.variable2, Symbol::Kind::Variable, statement.source, secondaryVariableType );
				secondaryVariableSymbol->isInitialized = true;
				this->currentScope->define( statement.variable2, secondaryVariableSymbol );
			}
		}
		for( ast::nodes::StatementSharedPointer& bodyStatement : statement.body ) {
			this->analyzeStatement( bodyStatement );
		}
		this->popScope();
	}
	
	void Analyzer::analyzeFunctionDeclaration( ast::nodes::FunctionDeclaration& declaration ) {
		if( this->currentScope->classType == nullptr ) {
			this->validateConstructorPromotion( declaration );
		}
		this->validateReservedMetadataName( declaration.name, declaration.source );
		if( declaration.isProperty ) {
			this->validatePropertyDeclaration( declaration );
		}
		std::unordered_set<std::string> savedCurrentGenericParams = this->currentGenericParameterNames;
		for( ast::nodes::GenericParameterSharedPointer& gp : declaration.genericParameters ) {
			this->currentGenericParameterNames.insert( gp->name );
		}
		std::vector<std::string> functionGenericNames;
		std::vector<std::pair<std::string, TypeSharedPointer>> savedFunctionGenericTypes;
		for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			TypeSharedPointer existing = this->typeRegistry.lookupType( genericParameter->name );
			savedFunctionGenericTypes.emplace_back( genericParameter->name, existing );
			GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
			for( ast::nodes::TypeNodeSharedPointer& constraint : genericParameter->constraints ) {
				TypeSharedPointer resolvedConstraintType = this->resolveType( constraint );
				if( resolvedConstraintType && resolvedConstraintType->isError() == false ) {
					genericParameterType->constraints.push_back( resolvedConstraintType );
				}
			}
			this->typeRegistry.registerType( genericParameter->name, genericParameterType );
			functionGenericNames.push_back( genericParameter->name );
		}
		std::unordered_set<std::string> allowedGenericNames( functionGenericNames.begin(), functionGenericNames.end() );
		if( declaration.isStatic == false && this->currentScope->isInsideClass() && this->currentScope->classType ) {
			TypeSharedPointer enclosingType = this->currentScope->classType;
			std::vector<TypeSharedPointer>* enclosingGenerics = nullptr;
			if( enclosingType->kind == Type::Kind::Class ) {
				enclosingGenerics = &std::dynamic_pointer_cast<ClassType>( enclosingType )->genericParameters;
			}
			else if( enclosingType->kind == Type::Kind::Struct ) {
				enclosingGenerics = &std::dynamic_pointer_cast<StructType>( enclosingType )->genericParameters;
			}
			else if( enclosingType->kind == Type::Kind::Interface ) {
				enclosingGenerics = &std::dynamic_pointer_cast<InterfaceType>( enclosingType )->genericParameters;
			}
			else if( enclosingType->kind == Type::Kind::Enum ) {
				enclosingGenerics = &std::dynamic_pointer_cast<EnumType>( enclosingType )->genericParameters;
			}
			if( enclosingGenerics != nullptr ) {
				for( TypeSharedPointer& parentGeneric : *enclosingGenerics ) {
					allowedGenericNames.insert( parentGeneric->name );
				}
			}
		}
		std::vector<std::pair<std::string, lookup::SourceSharedPointer>> foundGenericParams;
		for( ast::nodes::FunctionParameterSharedPointer& parameter : declaration.parameters ) {
			if( parameter->isSelf == false ) {
				collectGenericParamNamesFromType( parameter->type, this->typeRegistry, foundGenericParams );
			}
		}
		if( declaration.returnType != nullptr ) {
			collectGenericParamNamesFromType( declaration.returnType, this->typeRegistry, foundGenericParams );
		}
		std::unordered_set<std::string> reportedGenericNames;
		for( const std::pair<std::string, lookup::SourceSharedPointer>& found : foundGenericParams ) {
			if( allowedGenericNames.count( found.first ) == 0 && reportedGenericNames.count( found.first ) == 0 ) {
				reportedGenericNames.insert( found.first );
				std::string undeclaredGenericMessage = fmt::format( "unknown type \"{}\"", found.first );
				std::string genericHint = fmt::format( "if \"{}\" is a type parameter, declare it on the function signature, e.g. <{}>", found.first, found.first );
				this->diagnostic.error( found.second, undeclaredGenericMessage, genericHint );
			}
		}
		bool hasYieldExpression = false;
		for( ast::nodes::StatementSharedPointer& bodyStatement : declaration.body ) {
			if( statementContainsYield( bodyStatement ) ) {
				hasYieldExpression = true;
				break;
			}
		}
		TypeSharedPointer rawReturnType = declaration.returnType ? this->resolveType( declaration.returnType ) : this->typeRegistry.getVoid();
		bool returnsGeneratorType = rawReturnType && rawReturnType->kind == Type::Kind::Generator;
		if( hasYieldExpression && returnsGeneratorType == false ) {
			std::string generatorErrorMessage = fmt::format( "function \"{}\" contains \"yield\" but does not declare return type \"Generator<T>\"; use \"-> Generator<T>\" instead of \"-> T\"", declaration.name );
			this->diagnostic.error( declaration.source, generatorErrorMessage );
		}
		if( returnsGeneratorType ) {
			declaration.isGenerator = true;
		}
		std::vector<TypeSharedPointer> parameterTypes;
		std::vector<std::string> parameterNames;
		int variadicParamIndex = -1;
		int keywordParamIndex = -1;
		bool bodySeenVariadic = false;
		TypeSharedPointer variadicElemType;
		TypeSharedPointer kwargValType;
		std::vector<std::string> bodyKwOnlyNames;
		std::vector<TypeSharedPointer> bodyKwOnlyTypes;
		int paramTypeIndex = 0;
		size_t requiredParamCount = 0;
		for( ast::nodes::FunctionParameterSharedPointer& parameter : declaration.parameters ) {
			if( parameter->isSelf ) {
				bool isInsideTypeContext = this->currentScope->isInsideClass();
				if( isInsideTypeContext == false ) {
					ScopeSharedPointer searchScope = this->currentScope->parent();
					while( searchScope ) {
						if( searchScope->kind() == Scope::Kind::Class ) {
							isInsideTypeContext = true;
							break;
						}
						searchScope = searchScope->parent();
					}
				}
				if( isInsideTypeContext && this->currentScope->classType ) {
					parameterTypes.push_back( this->currentScope->classType );
					paramTypeIndex++;
				}
				else if( isInsideTypeContext == false ) {
					std::string selfErrorMessage = fmt::format( "parameter \"self\" is not allowed in free function \"{}\"; \"self\" can only be used in class or struct methods", declaration.name );
					this->diagnostic.error( parameter->source, selfErrorMessage );
				}
				continue;
			}
			TypeSharedPointer parameterType = this->resolveType( parameter->type );
			if( parameter->isVariadic ) {
				bodySeenVariadic = true;
				TypeSharedPointer elementType = parameterType;
				if( parameterType && parameterType->kind == Type::Kind::Array ) {
					elementType = std::static_pointer_cast<ArrayType>( parameterType )->elementType;
				}
				variadicElemType = elementType ? elementType : this->typeRegistry.getError();
				variadicParamIndex = paramTypeIndex;
				parameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::args::Name, { variadicElemType }, parameter->source ) );
			}
			else if( parameter->isKeyword ) {
				kwargValType = parameterType ? parameterType : this->typeRegistry.getError();
				keywordParamIndex = paramTypeIndex;
				parameterTypes.push_back( this->monomorphizeGenericType( qualname::classes::kwargs::Name, { kwargValType }, parameter->source ) );
			}
			else {
				parameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
				if( bodySeenVariadic && parameter->defaultValue ) {
					bodyKwOnlyNames.push_back( parameter->name );
					bodyKwOnlyTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
				}
				if( parameter->defaultValue == nullptr ) {
					requiredParamCount++;
				}
			}
			parameterNames.push_back( parameter->name );
			paramTypeIndex++;
		}
		TypeSharedPointer returnType = declaration.returnType ? this->resolveType( declaration.returnType ) : this->typeRegistry.getVoid();
		if( declaration.isAsync && returnType->kind != Type::Kind::Future ) {
			std::string asyncErrorMessage = fmt::format( "async function \"{}\" must declare return type as \"Future<T>\" (e.g. \"Future<{}>\")", declaration.name, returnType->name );
			this->diagnostic.error( declaration.source, asyncErrorMessage );
		}
		TypeSharedPointer exposedReturnType = returnType;
		if( declaration.isGenerator && returnType->kind != Type::Kind::Generator ) {
			exposedReturnType = this->typeRegistry.makeGenerator( returnType );
		}
		TypeSharedPointer functionType = this->typeRegistry.makeFunction( parameterTypes, exposedReturnType );
		FunctionTypeSharedPointer concreteFunctionType = std::static_pointer_cast<FunctionType>( functionType );
		concreteFunctionType->parameterNames = std::move( parameterNames );
		concreteFunctionType->variadicParameterIndex = variadicParamIndex;
		concreteFunctionType->keywordParameterIndex = keywordParamIndex;
		concreteFunctionType->variadicElementType = variadicElemType;
		concreteFunctionType->keywordValueType = kwargValType;
		concreteFunctionType->keywordOnlyParamNames = std::move( bodyKwOnlyNames );
		concreteFunctionType->keywordOnlyParamTypes = std::move( bodyKwOnlyTypes );
		concreteFunctionType->genericParameterNames = functionGenericNames;
		concreteFunctionType->requiredParameterCount = requiredParamCount;
		if( declaration.raisesTypes.empty() == false ) {
			for( ast::nodes::TypeNodeSharedPointer& raiseTypeNode : declaration.raisesTypes ) {
				TypeSharedPointer resolvedRaiseType = this->resolveType( raiseTypeNode );
				if( resolvedRaiseType ) {
					concreteFunctionType->exceptionTypes.push_back( resolvedRaiseType );
				}
			}
		}
		SymbolSharedPointer functionSymbol = std::make_shared<Symbol>( declaration.name, Symbol::Kind::Function, declaration.source, functionType );
		functionSymbol->access = declaration.access;
		functionSymbol->isInitialized = true;
		functionSymbol->sourceModule = this->currentPackageName;
		this->currentScope->define( declaration.name, functionSymbol );
		this->pushScope( Scope::Kind::Function );
		bool savedUserCodeStatus = this->isInUserCode_;
		std::unordered_set<std::string> savedImportedIdentifiers = this->userImportedIdentifiers_;
		std::unordered_map<std::string, std::unordered_set<std::string>> savedImportOrigins = this->currentImportOrigins_;
		std::string savedSourceFile = this->currentSourceFile_;
		if( declaration.source != nullptr ) {
			this->currentSourceFile_ = declaration.source->filename;
			std::unordered_map<std::string, ModuleImportScope>::iterator importScopeIterator =
				this->moduleImportScopes_.find( this->currentSourceFile_ );
			if( importScopeIterator != this->moduleImportScopes_.end() ) {
				this->isInUserCode_ = true;
				this->userImportedIdentifiers_ = importScopeIterator->second.identifiers;
				this->currentImportOrigins_ = importScopeIterator->second.origins;
			}
			else {
				this->isInUserCode_ = false;
				this->userImportedIdentifiers_.clear();
				this->currentImportOrigins_.clear();
			}
		}
		TypeSharedPointer bodyReturnType = returnType;
		if( declaration.isAsync && returnType->kind == Type::Kind::Future ) {
			bodyReturnType = std::static_pointer_cast<FutureType>( returnType )->innerType;
		}
		bool savedAsyncStatus = this->isInsideAsyncFunction;
		this->currentScope->returnType = bodyReturnType;
		this->currentReturnType = bodyReturnType;
		this->isInsideAsyncFunction = declaration.isAsync;
		std::vector<TypeSharedPointer> savedRaisesTypes = this->currentExceptionTypes;
		this->currentExceptionTypes.clear();
		for( ast::nodes::TypeNodeSharedPointer& raiseTypeNode : declaration.raisesTypes ) {
			TypeSharedPointer resolvedRaiseType = this->resolveType( raiseTypeNode );
			if( resolvedRaiseType ) {
				this->currentExceptionTypes.push_back( resolvedRaiseType );
			}
		}
		for( ast::nodes::FunctionParameterSharedPointer& parameter : declaration.parameters ) {
			if( parameter->isSelf ) {
				continue;
			}
			TypeSharedPointer parameterType = this->resolveType( parameter->type );
			if( parameter->isVariadic ) {
				TypeSharedPointer elementType = parameterType;
				if( parameterType && parameterType->kind == Type::Kind::Array ) {
					elementType = std::static_pointer_cast<ArrayType>( parameterType )->elementType;
				}
				parameterType = this->monomorphizeGenericType( qualname::classes::args::Name, { elementType ? elementType : this->typeRegistry.getError() }, parameter->source );
			}
			else if( parameter->isKeyword ) {
				parameterType = this->monomorphizeGenericType( qualname::classes::kwargs::Name, { parameterType ? parameterType : this->typeRegistry.getError() }, parameter->source );
			}
			SymbolSharedPointer parameterSymbol = std::make_shared<Symbol>( parameter->name, Symbol::Kind::Parameter, parameter->source, parameterType ? parameterType : this->typeRegistry.getError() );
			parameterSymbol->isMutable = parameter->isMutable;
			parameterSymbol->isInitialized = true;
			this->currentScope->define( parameter->name, parameterSymbol );
		}
		for( ast::nodes::DeclarationSharedPointer& nestedFunction : declaration.nestedFunctions ) {
			ast::nodes::FunctionDeclaration& nestedDecl = static_cast<ast::nodes::FunctionDeclaration&>( *nestedFunction );
			std::vector<TypeSharedPointer> preRegParamTypes;
			std::vector<std::string> preRegParamNames;
			int preRegVarIndex = -1;
			int preRegKwIndex = -1;
			TypeSharedPointer preRegVarElemType = nullptr;
			TypeSharedPointer preRegKwValType = nullptr;
			size_t preRegRequiredParamCount = 0;
			for( ast::nodes::FunctionParameterSharedPointer& param : nestedDecl.parameters ) {
				if( param->isSelf ) {
					continue;
				}
				TypeSharedPointer paramType = this->resolveType( param->type );
				if( param->isVariadic ) {
					preRegVarIndex = static_cast<int>( preRegParamTypes.size() );
					TypeSharedPointer elemType = paramType;
					if( paramType && paramType->kind == Type::Kind::Array ) {
						elemType = std::static_pointer_cast<ArrayType>( paramType )->elementType;
					}
					preRegVarElemType = elemType;
					paramType = this->monomorphizeGenericType( qualname::classes::args::Name, { elemType ? elemType : this->typeRegistry.getError() }, param->source );
				}
				else if( param->isKeyword ) {
					preRegKwIndex = static_cast<int>( preRegParamTypes.size() );
					preRegKwValType = paramType;
					paramType = this->monomorphizeGenericType( qualname::classes::kwargs::Name, { paramType ? paramType : this->typeRegistry.getError() }, param->source );
				}
				else {
					if( param->defaultValue == nullptr ) {
						preRegRequiredParamCount++;
					}
				}
				preRegParamTypes.push_back( paramType ? paramType : this->typeRegistry.getError() );
				preRegParamNames.push_back( param->name );
			}
			TypeSharedPointer preRegRetType = nestedDecl.returnType ? this->resolveType( nestedDecl.returnType ) : this->typeRegistry.getVoid();
			TypeSharedPointer preRegExposedRetType = preRegRetType;
			if( nestedDecl.isGenerator && preRegRetType->kind != Type::Kind::Generator ) {
				preRegExposedRetType = this->typeRegistry.makeGenerator( preRegRetType );
			}
			TypeSharedPointer preRegFuncType = this->typeRegistry.makeFunction( preRegParamTypes, preRegExposedRetType );
			FunctionTypeSharedPointer preRegConcrete = std::static_pointer_cast<FunctionType>( preRegFuncType );
			preRegConcrete->parameterNames = std::move( preRegParamNames );
			preRegConcrete->requiredParameterCount = preRegRequiredParamCount;
			preRegConcrete->variadicParameterIndex = preRegVarIndex;
			preRegConcrete->keywordParameterIndex = preRegKwIndex;
			preRegConcrete->variadicElementType = preRegVarElemType;
			preRegConcrete->keywordValueType = preRegKwValType;
			SymbolSharedPointer preRegSymbol = std::make_shared<Symbol>( nestedDecl.name, Symbol::Kind::Function, nestedDecl.source, preRegFuncType );
			preRegSymbol->access = nestedDecl.access;
			preRegSymbol->isInitialized = true;
			preRegSymbol->sourceModule = this->currentPackageName;
			this->currentScope->define( nestedDecl.name, preRegSymbol );
		}
		for( ast::nodes::StatementSharedPointer& bodyStatement : declaration.body ) {
			this->analyzeStatement( bodyStatement );
		}
		for( ast::nodes::DeclarationSharedPointer& nestedFunction : declaration.nestedFunctions ) {
			this->analyzeDeclaration( nestedFunction );
		}
		this->popScope();
		this->currentReturnType = nullptr;
		this->isInsideAsyncFunction = savedAsyncStatus;
		this->isInUserCode_ = savedUserCodeStatus;
		this->userImportedIdentifiers_ = savedImportedIdentifiers;
		this->currentImportOrigins_ = savedImportOrigins;
		this->currentSourceFile_ = savedSourceFile;
		this->currentExceptionTypes = savedRaisesTypes;
		for( const std::pair<std::string, TypeSharedPointer>& saved : savedFunctionGenericTypes ) {
			if( saved.second != nullptr ) {
				this->typeRegistry.registerType( saved.first, saved.second );
			}
			else {
				this->typeRegistry.unregisterType( saved.first );
			}
		}
		this->currentGenericParameterNames = savedCurrentGenericParams;
	}
	
	TypeSharedPointer Analyzer::analyzeIdentifierExpression( ast::nodes::IdentifierExpression& expression ) {
		TypeSharedPointer typeFromRegistry = this->resolveTypeByName( expression.name );
		if( typeFromRegistry ) {
			bool identifierDeclaredInModule = this->userImportedIdentifiers_.count( expression.name ) > 0;
			bool nestedTypeVisibleFromEnclosingScope = false;
			if( this->isInUserCode_ && identifierDeclaredInModule == false ) {
				ScopeSharedPointer enclosingScopeCursor = this->currentScope;
				while( enclosingScopeCursor != nullptr ) {
					if( scopeIsTypeOwnerScope( enclosingScopeCursor ) &&
						enclosingScopeCursor->classType->qualified.empty() == false &&
						typeFromRegistry->qualified == fmt::format( "{}.{}", enclosingScopeCursor->classType->qualified, expression.name ) ) {
						nestedTypeVisibleFromEnclosingScope = true;
						break;
					}
					enclosingScopeCursor = enclosingScopeCursor->parent();
				}
			}
			if( this->isInUserCode_ && this->userImportedIdentifiers_.empty() == false &&
				identifierDeclaredInModule == false && nestedTypeVisibleFromEnclosingScope == false ) {
				this->diagnostic.emit( diagnostic::Level::NameError, expression.source, fmt::format( "undefined type \"{}\"", expression.name ) );
				return this->typeRegistry.getError();
			}
			if( expression.typeArguments.empty() == false ) {
				ast::nodes::TypeNodeSharedPointer genericNode = std::make_shared<ast::nodes::GenericTypeNode>(
					expression.name, expression.typeArguments, expression.source );
				TypeSharedPointer monomorphized = this->resolveType( genericNode );
				if( monomorphized ) {
					return monomorphized;
				}
			}
			return typeFromRegistry;
		}
		std::vector<SymbolSharedPointer> variableCandidates = this->preferLocalModuleSymbols( expression.name, this->currentScope->lookupAll( expression.name ) );
		SymbolSharedPointer variableSymbol = variableCandidates.empty() ? nullptr : variableCandidates[0];
		if( variableSymbol == nullptr ) {
			this->diagnostic.emit( diagnostic::Level::NameError, expression.source, fmt::format( "undefined identifier \"{}\"", expression.name ) );
			return this->typeRegistry.getError();
		}
		if( this->isInUserCode_ && this->userImportedIdentifiers_.empty() == false && this->userImportedIdentifiers_.count( expression.name ) == 0 ) {
			if( variableSymbol->source != nullptr && variableSymbol->source->pathname != this->currentSourceFile_ && variableSymbol->source->filename != this->currentSourceFile_ ) {
				this->diagnostic.emit( diagnostic::Level::NameError, expression.source, fmt::format( "undefined identifier \"{}\"", expression.name ) );
				return this->typeRegistry.getError();
			}
		}
		expression.resolvedSymbol = variableSymbol;
		if( variableSymbol->ownership->isMoved ) {
			std::string movedErrorMessage = fmt::format( "use of moved value \"{}\"", expression.name );
			this->diagnostic.error( expression.source, movedErrorMessage );
		}
		if( variableSymbol->isInitialized == false ) {
			std::string uninitializedErrorMessage = fmt::format( "use of uninitialized variable \"{}\"", expression.name );
			this->diagnostic.error( expression.source, uninitializedErrorMessage );
		}
		this->validateAccessControl( variableSymbol, expression.source );
		if( variableSymbol->kind == Symbol::Kind::Function && variableSymbol->typeref != nullptr &&
			variableSymbol->typeref->kind == Type::Kind::Function &&
			std::static_pointer_cast<FunctionType>( variableSymbol->typeref )->isExtern == false &&
			this->expectedTypeHint != nullptr && this->expectedTypeHint->kind == Type::Kind::Callable &&
			this->isCallableSymbolAssignable( this->expectedTypeHint, nullptr, variableSymbol->typeref ) ) {
			return this->expectedTypeHint;
		}
		return variableSymbol->typeref;
	}
	
	bool Analyzer::isCallableNarrowingCompatible( const TypeSharedPointer& sourceType, const TypeSharedPointer& targetType ) {
		if( sourceType == nullptr || targetType == nullptr || targetType->kind != Type::Kind::Callable ) {
			return false;
		}
		if( sourceType->kind == Type::Kind::Callable ) {
			return this->typeRegistry.isAssignable( targetType, sourceType );
		}
		if( sourceType->kind == Type::Kind::Union ) {
			UnionTypeSharedPointer unionType = std::dynamic_pointer_cast<UnionType>( sourceType );
			if( unionType == nullptr ) {
				return false;
			}
			for( const TypeSharedPointer& memberType : unionType->types ) {
				if( this->isCallableNarrowingCompatible( memberType, targetType ) ) {
					return true;
				}
			}
			return false;
		}
		if( sourceType->kind == Type::Kind::Optional ) {
			OptionalTypeSharedPointer optionalType = std::dynamic_pointer_cast<OptionalType>( sourceType );
			if( optionalType == nullptr ) {
				return false;
			}
			return this->isCallableNarrowingCompatible( optionalType->inner, targetType );
		}
		return false;
	}
	
	bool Analyzer::isForbiddenImplicitCallableNarrowing( const TypeSharedPointer& expectedType, const TypeSharedPointer& actualType ) {
		if( expectedType == nullptr || actualType == nullptr ) {
			return false;
		}
		if( expectedType->kind != Type::Kind::Callable ) {
			return false;
		}
		return actualType->kind == Type::Kind::Optional || actualType->kind == Type::Kind::Union;
	}
	
	bool Analyzer::isExpectedTypeCompatibleWithArgument( const TypeSharedPointer& expectedType, const ast::nodes::ExpressionSharedPointer& argumentExpression, const TypeSharedPointer& actualType ) {
		if( this->isForbiddenImplicitCallableNarrowing( expectedType, actualType ) ) {
			return false;
		}
		if( expectedType == nullptr || actualType == nullptr ) {
			return false;
		}
		if( this->typeRegistry.isAssignable( expectedType, actualType ) ) {
			return true;
		}
		return this->isCallableSymbolAssignable( expectedType, argumentExpression, actualType );
	}
	
	bool Analyzer::isRejectedCallableConversion( const TypeSharedPointer& targetType, const ast::nodes::ExpressionSharedPointer& valueExpression, const TypeSharedPointer& valueType ) {
		if( targetType == nullptr || valueType == nullptr || valueExpression == nullptr ) {
			return false;
		}
		if( targetType->kind != Type::Kind::Callable ) {
			return false;
		}
		if( valueType->kind == Type::Kind::Union || valueType->kind == Type::Kind::Optional ) {
			return true;
		}
		if( valueType->kind != Type::Kind::Function ) {
			return false;
		}
		if( valueExpression->kind == ast::Node::Kind::LambdaExpression ) {
			return false;
		}
		if( valueExpression->kind == ast::Node::Kind::IdentifierExpression ) {
			ast::nodes::IdentifierExpression& identifierExpression = static_cast<ast::nodes::IdentifierExpression&>( *valueExpression );
			if( identifierExpression.resolvedSymbol != nullptr &&
				identifierExpression.resolvedSymbol->kind == Symbol::Kind::Function &&
				identifierExpression.resolvedSymbol->typeref != nullptr &&
				identifierExpression.resolvedSymbol->typeref->kind == Type::Kind::Function &&
				std::static_pointer_cast<FunctionType>( identifierExpression.resolvedSymbol->typeref )->isExtern == false ) {
				return false;
			}
		}
		return true;
	}
	
	bool Analyzer::isCallableSymbolAssignable( const TypeSharedPointer& targetType, const ast::nodes::ExpressionSharedPointer& valueExpression, const TypeSharedPointer& valueType ) {
		if( targetType == nullptr || valueType == nullptr ) {
			return false;
		}
		if( targetType->kind == Type::Kind::Union ) {
			UnionTypeSharedPointer unionTargetType = std::dynamic_pointer_cast<UnionType>( targetType );
			if( unionTargetType == nullptr ) {
				return false;
			}
			for( TypeSharedPointer& memberType : unionTargetType->types ) {
				if( this->isCallableSymbolAssignable( memberType, valueExpression, valueType ) ) {
					return true;
				}
			}
			return false;
		}
		if( targetType->kind == Type::Kind::Optional ) {
			OptionalTypeSharedPointer optionalTargetType = std::dynamic_pointer_cast<OptionalType>( targetType );
			if( optionalTargetType == nullptr ) {
				return false;
			}
			return this->isCallableSymbolAssignable( optionalTargetType->inner, valueExpression, valueType );
		}
		if( targetType->kind != Type::Kind::Callable ) {
			return false;
		}
		if( valueType->kind == Type::Kind::Callable ) {
			return this->typeRegistry.isAssignable( targetType, valueType );
		}
		if( valueType->kind != Type::Kind::Function ) {
			return false;
		}
		if( valueExpression != nullptr && this->isRejectedCallableConversion( targetType, valueExpression, valueType ) ) {
			return false;
		}
		CallableTypeSharedPointer targetCallableType = std::dynamic_pointer_cast<CallableType>( targetType );
		FunctionTypeSharedPointer sourceFunctionType = std::dynamic_pointer_cast<FunctionType>( valueType );
		if( targetCallableType == nullptr || sourceFunctionType == nullptr || sourceFunctionType->isExtern ) {
			return false;
		}
		if( targetCallableType->parameterTypes.size() != sourceFunctionType->parameterTypes.size() ) {
			return false;
		}
		for( size_t parameterIndex = 0; parameterIndex < targetCallableType->parameterTypes.size(); parameterIndex++ ) {
			if( this->typeRegistry.isAssignable( targetCallableType->parameterTypes[parameterIndex],sourceFunctionType->parameterTypes[parameterIndex] ) == false ) {
				return false;
			}
		}
		return this->typeRegistry.isAssignable( targetCallableType->returnType,sourceFunctionType->returnType );
	}
	
	void Analyzer::analyzeIfStatement( ast::nodes::IfStatement& statement ) {
		TypeSharedPointer conditionType = this->analyzeExpression( statement.condition );
		if( conditionType && conditionType->isBool() == false && conditionType->kind != Type::Kind::Optional && conditionType->isError() == false ) {
			std::string conditionErrorMessage = fmt::format( "condition must be of type \"bool\", found \"{}\"", conditionType->toString() );
			this->diagnostic.error( statement.condition->source, conditionErrorMessage );
		}
		this->pushScope( Scope::Kind::Block );
		for( ast::nodes::StatementSharedPointer& thenStatement : statement.thenBody ) {
			this->analyzeStatement( thenStatement );
		}
		this->popScope();
		for( std::pair<ast::nodes::ExpressionSharedPointer,std::vector<ast::nodes::StatementSharedPointer>>& elifBranch : statement.elifBranches ) {
			ast::nodes::ExpressionSharedPointer& elifCondition = elifBranch.first;
			std::vector<ast::nodes::StatementSharedPointer>& elifBody = elifBranch.second;
			TypeSharedPointer elifConditionType = this->analyzeExpression( elifCondition );
			if( elifConditionType && elifConditionType->isBool() == false && elifConditionType->kind != Type::Kind::Optional && elifConditionType->isError() == false ) {
				this->diagnostic.error( elifCondition->source, "condition must be of type \"bool\"" );
			}
			this->pushScope( Scope::Kind::Block );
			for( ast::nodes::StatementSharedPointer& elifStatement : elifBody ) {
				this->analyzeStatement( elifStatement );
			}
			this->popScope();
		}
		if( statement.elseBody.empty() == false ) {
			this->pushScope( Scope::Kind::Block );
			for( ast::nodes::StatementSharedPointer& elseStatement : statement.elseBody ) {
				this->analyzeStatement( elseStatement );
			}
			this->popScope();
		}
	}
	
	void Analyzer::analyzeImplementDeclaration( ast::nodes::ImplementDeclaration& declaration ) {
		TypeSharedPointer targetType = this->resolveType( declaration.targetType );
		if( targetType == nullptr ) {
			this->diagnostic.error( declaration.source, "cannot resolve impl target type" );
			return;
		}
		this->pushScope( Scope::Kind::Class );
		this->currentScope->classType = targetType;
		for( ast::nodes::DeclarationSharedPointer& methodDeclaration : declaration.methods ) {
			if( methodDeclaration != nullptr && methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				this->validateConstructorPromotion( static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration ) );
			}
			this->analyzeDeclaration( methodDeclaration );
		}
		this->popScope();
	}
	
	TypeSharedPointer Analyzer::analyzeIndexExpression( ast::nodes::IndexExpression& expression ) {
		TypeSharedPointer objectType = this->analyzeExpression( expression.object );
		TypeSharedPointer indexType = this->analyzeExpression( expression.index );
		if( objectType == nullptr || objectType->isError() ) {
			return this->typeRegistry.getError();
		}
		if( objectType->kind == Type::Kind::Array ) {
			if( indexType && indexType->isIntegral() == false ) {
				this->diagnostic.error( expression.index->source, "array index must be an integer" );
			}
			return std::static_pointer_cast<ArrayType>( objectType )->elementType;
		}
		if( objectType->kind == Type::Kind::Class || objectType->kind == Type::Kind::Struct ) {
			ClassTypeSharedPointer classType = std::dynamic_pointer_cast<ClassType>( objectType );
			if( classType ) {
				bool implementsIndexable = false;
				std::vector<TypeSharedPointer> interfacesToCheck = classType->interfaces;
				if( classType->astDeclaration ) {
					TypeSharedPointer baseTemplateType = this->typeRegistry.lookupType( classType->astDeclaration->name );
					if( baseTemplateType && baseTemplateType->kind == Type::Kind::Class ) {
						ClassTypeSharedPointer baseClassType = std::static_pointer_cast<ClassType>( baseTemplateType );
						for( TypeSharedPointer& iface : baseClassType->interfaces ) {
							interfacesToCheck.push_back( iface );
						}
					}
				}
				std::vector<TypeSharedPointer> checkedInterfaces;
				while( interfacesToCheck.empty() == false ) {
					TypeSharedPointer currentInterface = interfacesToCheck.back();
					interfacesToCheck.pop_back();
					if( currentInterface == nullptr || std::find( checkedInterfaces.begin(), checkedInterfaces.end(), currentInterface ) != checkedInterfaces.end() ) {
						continue;
					}
					checkedInterfaces.push_back( currentInterface );
					std::string baseName = currentInterface->name;
					size_t angleBracketPos = baseName.find( '<' );
					if( angleBracketPos != std::string::npos ) {
						baseName = baseName.substr( 0, angleBracketPos );
					}
					if( currentInterface->qualified.find( qualname::Indexable ) == 0 || baseName == qualname::interfaces::indexable::Name ) {
						implementsIndexable = true;
						break;
					}
					if( currentInterface->kind == Type::Kind::Interface ) {
						InterfaceTypeSharedPointer ifaceType = std::static_pointer_cast<InterfaceType>( currentInterface );
						for( TypeSharedPointer& parentInterface : ifaceType->parentInterfaces ) {
							interfacesToCheck.push_back( parentInterface );
						}
						if( ifaceType->parentInterfaces.empty() && ifaceType->astDeclaration ) {
							for( ast::nodes::TypeNodeSharedPointer& parentNode : ifaceType->astDeclaration->parentInterfaces ) {
								std::string parentName;
								if( parentNode->kind == ast::Node::Kind::SimpleType ) {
									parentName = static_cast<ast::nodes::SimpleTypeNode&>( *parentNode ).name;
								}
								else if( parentNode->kind == ast::Node::Kind::GenericType ) {
									parentName = static_cast<ast::nodes::GenericTypeNode&>( *parentNode ).name;
								}
								if( parentName.empty() == false ) {
									TypeSharedPointer resolvedType = this->typeRegistry.lookupType( parentName );
									if( resolvedType ) {
										interfacesToCheck.push_back( resolvedType );
									}
								}
							}
						}
					}
				}
				if( implementsIndexable ) {
					MethodInfo* getMethod = classType->findMethod( qualname::interfaces::indexable::methods::Get );
					if( getMethod && getMethod->type && getMethod->type->kind == Type::Kind::Function ) {
						FunctionTypeSharedPointer functionType = std::static_pointer_cast<FunctionType>( getMethod->type );
						return functionType->returnType;
					}
				}
			}
		}
		if( objectType->kind == Type::Kind::Interface ) {
			InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( objectType );
			std::vector<TypeSharedPointer> typesToCheck;
			typesToCheck.push_back( interfaceType );
			for( TypeSharedPointer& parentInterface : interfaceType->parentInterfaces ) {
				typesToCheck.push_back( parentInterface );
			}
			if( interfaceType->parentInterfaces.empty() && interfaceType->astDeclaration ) {
				for( ast::nodes::TypeNodeSharedPointer& parentNode : interfaceType->astDeclaration->parentInterfaces ) {
					std::string parentName;
					if( parentNode->kind == ast::Node::Kind::SimpleType ) {
						parentName = static_cast<ast::nodes::SimpleTypeNode&>( *parentNode ).name;
					}
					else if( parentNode->kind == ast::Node::Kind::GenericType ) {
						parentName = static_cast<ast::nodes::GenericTypeNode&>( *parentNode ).name;
					}
					if( parentName.empty() == false ) {
						TypeSharedPointer resolvedType = this->typeRegistry.lookupType( parentName );
						if( resolvedType ) {
							typesToCheck.push_back( resolvedType );
						}
					}
				}
			}
			for( TypeSharedPointer& checkType : typesToCheck ) {
				std::string checkBaseName = checkType->name;
				size_t angleBracketPos = checkBaseName.find( '<' );
				if( angleBracketPos != std::string::npos ) {
					checkBaseName = checkBaseName.substr( 0, angleBracketPos );
				}
				if( checkType->qualified.find( qualname::Indexable ) == 0 || checkBaseName == qualname::interfaces::indexable::Name ) {
					MethodInfo* getMethod = interfaceType->findMethod( qualname::interfaces::indexable::methods::Get );
					if( getMethod && getMethod->type && getMethod->type->kind == Type::Kind::Function ) {
						FunctionTypeSharedPointer functionType = std::static_pointer_cast<FunctionType>( getMethod->type );
						TypeSharedPointer returnType = functionType->returnType;
						if( interfaceType->typeSubstitutions.empty() == false && returnType->kind == Type::Kind::GenericParameter ) {
							std::string paramName = returnType->name;
							std::unordered_map<std::string, uranite::semantic::TypeSharedPointer>::iterator substitution = interfaceType->typeSubstitutions.find( paramName );
							if( substitution != interfaceType->typeSubstitutions.end() ) {
								return substitution->second;
							}
						}
						return returnType;
					}
				}
			}
		}
		std::string notIndexableErrorMessage = fmt::format( "type \"{}\" is not indexable", objectType->toString() );
		this->diagnostic.error( expression.source, notIndexableErrorMessage );
		return this->typeRegistry.getError();
	}
	
	void Analyzer::analyzeInterfaceDeclaration( ast::nodes::InterfaceDeclaration& declaration ) {
		this->validateReservedMetadataName( declaration.name, declaration.source );
		InterfaceTypeSharedPointer interfaceType = std::dynamic_pointer_cast<InterfaceType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Interface, declaration.name, declaration.source, &declaration ) );
		if( interfaceType == nullptr ) {
			return;
		}
		std::unordered_set<std::string> savedCurrentGenericParams = this->currentGenericParameterNames;
		for( ast::nodes::GenericParameterSharedPointer& gp : declaration.genericParameters ) {
			this->currentGenericParameterNames.insert( gp->name );
		}
		bool isAlreadyPreRegistered = interfaceType->methods.empty() == false;
		if( isAlreadyPreRegistered == false ) {
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
				GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
				interfaceType->genericParameters.push_back( genericParameterType );
				this->typeRegistry.registerType( genericParameter->name, genericParameterType );
			}
			for( ast::nodes::TypeNodeSharedPointer& parentInterfaceNode : declaration.parentInterfaces ) {
				TypeSharedPointer parentInterfaceType = this->resolveType( parentInterfaceNode );
				if( parentInterfaceType ) {
					interfaceType->parentInterfaces.push_back( parentInterfaceType );
					if( parentInterfaceType->kind == Type::Kind::Interface ) {
						InterfaceTypeSharedPointer parentInterface = std::static_pointer_cast<InterfaceType>( parentInterfaceType );
						for( MethodInfo& methodInfo : parentInterface->methods ) {
							interfaceType->methods.push_back( methodInfo );
						}
					}
				}
			}
		}
		else {
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
				GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
				interfaceType->genericParameters.push_back( genericParameterType );
				this->typeRegistry.registerType( genericParameter->name, genericParameterType );
			}
			if( interfaceType->genericParameters.empty() ) {
				for( TypeSharedPointer& genericParameter : interfaceType->genericParameters ) {
					this->typeRegistry.registerType( genericParameter->name, genericParameter );
				}
			}
		}
		this->pushScope( Scope::Kind::Class );
		this->currentScope->classType = interfaceType;
		for( ast::nodes::DeclarationSharedPointer& methodDeclaration : declaration.methods ) {
			if( methodDeclaration != nullptr && methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				this->validateConstructorPromotion( static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration ) );
			}
			this->analyzeDeclaration( methodDeclaration );
			if( isAlreadyPreRegistered == false && methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
				std::vector<TypeSharedPointer> parameterTypes;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDeclaration.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterType = this->resolveType( parameter->type );
					parameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
				}
				TypeSharedPointer returnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer functionType = this->typeRegistry.makeFunction( parameterTypes, returnType );
				MethodInfo methodInformation;
				methodInformation.name = functionDeclaration.name;
				methodInformation.type = functionType;
				methodInformation.access = functionDeclaration.access;
				methodInformation.isVirtual = true;
				methodInformation.isOverride = false;
				methodInformation.isStatic = functionDeclaration.isStatic;
				methodInformation.isFinal = false;
				methodInformation.isProperty = functionDeclaration.isProperty;
				methodInformation.virtualTableIndex = -1;
				interfaceType->methods.push_back( methodInformation );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : declaration.nestedDeclarations ) {
			this->analyzeDeclaration( nestedDeclaration );
		}
		this->popScope();
		this->currentGenericParameterNames = savedCurrentGenericParams;
	}
	
	void Analyzer::analyzeMatchStatement( ast::nodes::MatchStatement& statement ) {
		this->analyzeExpression( statement.subject );
		for( ast::nodes::MatchArmNodeSharedPointer& matchArm : statement.arms ) {
			this->pushScope( Scope::Kind::Block );
			this->analyzeExpression( matchArm->pattern );
			if( matchArm->guard ) {
				this->analyzeExpression( matchArm->guard );
			}
			for( ast::nodes::StatementSharedPointer& armStatement : matchArm->body ) {
				this->analyzeStatement( armStatement );
			}
			this->popScope();
		}
	}
	
	bool Analyzer::isReservedMetadataName( const std::string& name ) const {
		return name == qualname::fields::MetadataName
			|| name == qualname::fields::MetadataPackage
			|| name == qualname::fields::MetadataQualified;
	}
	
	void Analyzer::validateReservedMetadataName( const std::string& name, const lookup::SourceSharedPointer& source ) {
		if( this->isReservedMetadataName( name ) ) {
			std::string reservedMetadataErrorMessage = fmt::format( "cannot declare \"{}\" because it is a reserved builtin metadata name", name );
			this->diagnostic.error( source, reservedMetadataErrorMessage );
		}
	}
	
	TypeSharedPointer Analyzer::analyzeMetadataMemberAccess( ast::nodes::MemberAccessExpression& expression, TypeSharedPointer receiverType ) {
		
		TypeSharedPointer metadataType = receiverType;
		bool metadataIsParent = expression.object->kind == ast::Node::Kind::ParentExpression;
		bool metadataIsSelf = expression.object->kind == ast::Node::Kind::SelfExpression;
		if( metadataIsParent ) {
			ScopeSharedPointer currentSearchingScope = this->currentScope;
			ClassTypeSharedPointer currentClassType = nullptr;
			while( currentSearchingScope ) {
				if( currentSearchingScope->classType ) {
					currentClassType = std::static_pointer_cast<semantic::ClassType>( currentSearchingScope->classType );
					break;
				}
				currentSearchingScope = currentSearchingScope->parent();
			}
			if( currentClassType == nullptr ) {
				this->diagnostic.error( expression.source, "\"parent\" used outside of class context" );
				return this->typeRegistry.getError();
			}
			if( currentClassType->baseClass == nullptr ) {
				this->diagnostic.error( expression.source, "\"parent\" used in class with no base class" );
				return this->typeRegistry.getError();
			}
			metadataType = currentClassType->baseClass;
		}
		else if( metadataIsSelf ) {
			ScopeSharedPointer currentSearchingScope = this->currentScope;
			while( currentSearchingScope ) {
				if( currentSearchingScope->classType ) {
					metadataType = currentSearchingScope->classType;
					break;
				}
				currentSearchingScope = currentSearchingScope->parent();
			}
			if( metadataType == nullptr ) {
				this->diagnostic.error( expression.source, "\"self\" used outside of class context" );
				return this->typeRegistry.getError();
			}
		}
		else if( metadataType != nullptr && metadataType->kind == Type::Kind::Optional ) {
			OptionalTypeSharedPointer optionalType = std::static_pointer_cast<OptionalType>( metadataType );
			metadataType = optionalType->inner;
		}
		std::string metadataName;
		std::string metadataPackage;
		std::string metadataQualified;
		bool metadataResolved = false;
		bool metadataIsDynamic = false;
		if( metadataType != nullptr ) {
			switch( metadataType->kind ) {
				case Type::Kind::Class: {
					ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( metadataType );
					ClassTypeSharedPointer entityType = classType;
					if( classType->astDeclaration != nullptr ) {
						ClassTypeSharedPointer baseClassType = std::dynamic_pointer_cast<ClassType>( this->typeRegistry.lookupType( classType->astDeclaration->name ) );
						if( baseClassType != nullptr ) {
							entityType = baseClassType;
						}
					}
					metadataName = entityType->name;
					metadataPackage = entityType->package;
					metadataQualified = entityType->qualified;
					metadataResolved = true;
					metadataIsDynamic = metadataIsParent == false && entityType->isFinal == false;
					if( metadataIsSelf ) {
						metadataIsDynamic = entityType->isFinal == false;
					}
					break;
				}
				case Type::Kind::Struct: {
					StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( metadataType );
					StructTypeSharedPointer entityType = structType;
					if( structType->astDeclaration != nullptr ) {
						StructTypeSharedPointer baseStructType = std::dynamic_pointer_cast<StructType>( this->typeRegistry.lookupType( structType->astDeclaration->name ) );
						if( baseStructType != nullptr ) {
							entityType = baseStructType;
						}
					}
					metadataName = entityType->name;
					metadataPackage = entityType->package;
					metadataQualified = entityType->qualified;
					metadataResolved = true;
					break;
				}
				case Type::Kind::Enum: {
					metadataName = metadataType->name;
					metadataPackage = metadataType->package;
					metadataQualified = metadataType->qualified;
					metadataResolved = true;
					break;
				}
				case Type::Kind::Interface: {
					metadataName = metadataType->name;
					metadataPackage = metadataType->package;
					metadataQualified = metadataType->qualified;
					metadataResolved = true;
					metadataIsDynamic = metadataIsParent == false;
					if( metadataIsSelf ) {
						metadataIsDynamic = true;
					}
					break;
				}
				case Type::Kind::Trait: {
					metadataName = metadataType->name;
					metadataPackage = metadataType->package;
					metadataQualified = metadataType->qualified;
					metadataResolved = true;
					break;
				}
				default: {
					metadataResolved = false;
					break;
				}
			}
		}
		if( metadataResolved == false ) {
			std::string metadataErrorMessage = fmt::format( "metadata field \"{}\" is only available on entities, modules, instances, self, parent, or typeof results", expression.member );
			this->diagnostic.error( expression.source, metadataErrorMessage );
			return this->typeRegistry.getError();
		}
		if( expression.object->kind == ast::Node::Kind::IdentifierExpression ) {
			ast::nodes::IdentifierExpression& identifierExpression = static_cast<ast::nodes::IdentifierExpression&>( *expression.object );
			TypeSharedPointer identifierType = this->typeRegistry.lookupType( identifierExpression.name );
			if( identifierType != nullptr ) {
				metadataName = identifierExpression.name;
				metadataPackage = identifierType->package;
				metadataQualified = metadataName;
				if( metadataPackage.empty() == false ) {
					metadataQualified = fmt::format( "{}.{}", metadataPackage, metadataName );
				}
				metadataIsDynamic = false;
			}
		}
		if( metadataIsDynamic == false ) {
			std::string metadataValue = metadataName;
			if( expression.member != qualname::fields::MetadataName ) {
				metadataValue = expression.member == qualname::fields::MetadataPackage ? metadataPackage : metadataQualified;
			}
			expression.builtinMetadataValue = metadataValue;
		}
		TypeSharedPointer stringType = this->typeRegistry.lookupType( qualname::classes::string::Name );
		if( stringType == nullptr ) {
			stringType = this->typeRegistry.getString();
		}
		return stringType;
	}
	
	TypeSharedPointer Analyzer::analyzeMemberAccessExpression( ast::nodes::MemberAccessExpression& expression ) {
		TypeSharedPointer objectType = this->analyzeExpression( expression.object );
		if( objectType == nullptr || objectType->isError() ) {
			return this->typeRegistry.getError();
		}
		if( this->completionPosition != nullptr &&
			this->completionPosition->location->line == expression.source->location->line &&
			this->completionPosition->location->column >= expression.source->location->column ) {
			this->collectTypeCompletions( objectType, expression.source );
		}
		if( this->isReservedMetadataName( expression.member ) ) {
			return this->analyzeMetadataMemberAccess( expression, objectType );
		}
		if( objectType->kind == Type::Kind::Class ) {
			ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( objectType );
			FieldInfo* fieldInformation = classType->findField( expression.member );
			if( fieldInformation == nullptr && classType->astDeclaration ) {
				ClassTypeSharedPointer baseClassType = std::dynamic_pointer_cast<ClassType>( this->typeRegistry.lookupType( classType->astDeclaration->name ) );
				if( baseClassType ) {
					fieldInformation = baseClassType->findField( expression.member );
				}
			}
			if( fieldInformation ) {
				if( this->isAnalyzingAssignTarget_ == false && fieldInformation->isInitialized == false && expression.object && expression.object->kind == ast::Node::Kind::SelfExpression ) {
					std::string uninitializedFieldErrorMessage = fmt::format( "use of uninitialized field \"{}\" of class \"{}\"", expression.member, classType->qualified );
					this->diagnostic.error( expression.source, uninitializedFieldErrorMessage );
				}
				TypeSharedPointer fieldType = fieldInformation->type;
				lookup::SourceSharedPointer memberSource = expression.memberSource ? expression.memberSource : expression.source;
				SymbolSharedPointer fieldSymbol = std::make_shared<Symbol>( fieldInformation->name, Symbol::Kind::Field, memberSource, fieldType );
				expression.resolvedMemberSymbol = fieldSymbol;
				expression.resolvedSymbol = fieldSymbol;
				if( fieldType && fieldType->kind == Type::Kind::GenericParameter ) {
					GenericParameterTypeSharedPointer genericParameter = std::static_pointer_cast<GenericParameterType>( fieldType );
					std::unordered_map<std::string,TypeSharedPointer>::iterator substitutionIterator = classType->typeSubstitutions.find( genericParameter->name );
					if( substitutionIterator != classType->typeSubstitutions.end() ) {
						return substitutionIterator->second;
					}
				}
				return fieldType;
			}
			MethodInfo* methodInformation = classType->findMethod( expression.member );
			if( methodInformation == nullptr && classType->astDeclaration ) {
				ClassTypeSharedPointer baseClassType = std::dynamic_pointer_cast<ClassType>( this->typeRegistry.lookupType( classType->astDeclaration->name ) );
				if( baseClassType ) {
					methodInformation = baseClassType->findMethod( expression.member );
				}
			}
			if( methodInformation && methodInformation->isProperty ) {
				this->rejectPropertyAssignment( expression );
				FunctionTypeSharedPointer functionType = std::dynamic_pointer_cast<FunctionType>( methodInformation->type );
				if( functionType ) {
					TypeSharedPointer returnType = functionType->returnType;
					if( returnType && returnType->kind == Type::Kind::GenericParameter ) {
						GenericParameterTypeSharedPointer genericParameter = std::static_pointer_cast<GenericParameterType>( returnType );
						std::unordered_map<std::string,TypeSharedPointer>::iterator substitutionIterator = classType->typeSubstitutions.find( genericParameter->name );
						if( substitutionIterator != classType->typeSubstitutions.end() ) {
							return substitutionIterator->second;
						}
					}
					return returnType;
				}
				return this->typeRegistry.getError();
			}
		}
		else if( objectType->kind == Type::Kind::Struct ) {
			StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( objectType );
			FieldInfo* fieldInformation = structType->findField( expression.member );
			if( fieldInformation == nullptr && structType->astDeclaration ) {
				StructTypeSharedPointer baseStructType = std::dynamic_pointer_cast<StructType>( this->typeRegistry.lookupType( structType->astDeclaration->name ) );
				if( baseStructType ) {
					fieldInformation = baseStructType->findField( expression.member );
				}
			}
			if( fieldInformation ) {
				if( this->isAnalyzingAssignTarget_ == false && fieldInformation->isInitialized == false && expression.object && expression.object->kind == ast::Node::Kind::SelfExpression ) {
					std::string uninitializedFieldErrorMessage = fmt::format( "use of uninitialized field \"{}\" of struct \"{}\"", expression.member, structType->qualified );
					this->diagnostic.error( expression.source, uninitializedFieldErrorMessage );
				}
				TypeSharedPointer fieldType = fieldInformation->type;
				lookup::SourceSharedPointer memberSource = expression.memberSource ? expression.memberSource : expression.source;
				SymbolSharedPointer fieldSymbol = std::make_shared<Symbol>( fieldInformation->name, Symbol::Kind::Field, memberSource, fieldType );
				expression.resolvedMemberSymbol = fieldSymbol;
				expression.resolvedSymbol = fieldSymbol;
				if( fieldType && fieldType->kind == Type::Kind::GenericParameter ) {
					GenericParameterTypeSharedPointer genericParameter = std::static_pointer_cast<GenericParameterType>( fieldType );
					std::unordered_map<std::string,TypeSharedPointer>::iterator substitutionIterator = structType->typeSubstitutions.find( genericParameter->name );
					if( substitutionIterator != structType->typeSubstitutions.end() ) {
						return substitutionIterator->second;
					}
				}
				return fieldType;
			}
			MethodInfo* methodInformation = structType->findMethod( expression.member );
			if( methodInformation == nullptr && structType->astDeclaration ) {
				StructTypeSharedPointer baseStructType = std::dynamic_pointer_cast<StructType>( this->typeRegistry.lookupType( structType->astDeclaration->name ) );
				if( baseStructType ) {
					methodInformation = baseStructType->findMethod( expression.member );
				}
			}
			if( methodInformation && methodInformation->isProperty ) {
				this->rejectPropertyAssignment( expression );
				FunctionTypeSharedPointer functionType = std::dynamic_pointer_cast<FunctionType>( methodInformation->type );
				if( functionType ) {
					TypeSharedPointer returnType = functionType->returnType;
					if( returnType && returnType->kind == Type::Kind::GenericParameter ) {
						GenericParameterTypeSharedPointer genericParameter = std::static_pointer_cast<GenericParameterType>( returnType );
						std::unordered_map<std::string,TypeSharedPointer>::iterator substitutionIterator = structType->typeSubstitutions.find( genericParameter->name );
						if( substitutionIterator != structType->typeSubstitutions.end() ) {
							return substitutionIterator->second;
						}
					}
					return returnType;
				}
				return this->typeRegistry.getError();
			}
		}
		else if( objectType->kind == Type::Kind::Tuple ) {
			TupleTypeSharedPointer tupleType = std::static_pointer_cast<TupleType>( objectType );
			try {
				int tupleIndex = std::stoi( expression.member );
				if( tupleIndex >= 0 && static_cast<size_t>(tupleIndex) < tupleType->elements.size() ) {
					return tupleType->elements[tupleIndex];
				}
			}
			catch( ... ) {
			}
		}
		else if( objectType->kind == Type::Kind::Enum ) {
			EnumTypeSharedPointer enumType = std::static_pointer_cast<EnumType>( objectType );
			if( expression.member == qualname::fields::Name ) {
				TypeSharedPointer enumNameWrapperType = this->typeRegistry.lookupType( qualname::classes::string::Name );
				return enumNameWrapperType != nullptr ? enumNameWrapperType : this->typeRegistry.lookupPrimitive( qualname::classes::string::Name );
			}
			if( expression.member == qualname::fields::Value ) {
				if( enumType->backedType ) {
					return enumType->backedType;
				}
				TypeSharedPointer enumValueWrapperType = this->typeRegistry.lookupType( qualname::classes::i32::Name );
				return enumValueWrapperType != nullptr ? enumValueWrapperType : this->typeRegistry.getInteger32();
			}
			if( enumType->variants.empty() && enumType->astDeclaration != nullptr ) {
				this->analyzeEnumDeclaration( *enumType->astDeclaration );
			}
			if( enumType->findVariant( expression.member ) ) {
				return objectType;
			}
			std::vector<MethodInfo>::iterator methodIterator = std::find_if(
				enumType->methods.begin(),
				enumType->methods.end(),
				[&]( const MethodInfo& methodInformation ) {
					return methodInformation.name == expression.member;
				}
			);
			if( methodIterator != enumType->methods.end() && methodIterator->isProperty ) {
				this->rejectPropertyAssignment( expression );
				return this->typeRegistry.getError();
			}
			if( methodIterator == enumType->methods.end() ) {
				std::string noEnumMemberErrorMessage = fmt::format( "no variant or property \"{}\" in enum \"{}\"", expression.member, objectType->toString() );
				this->diagnostic.error( expression.source, noEnumMemberErrorMessage );
				return this->typeRegistry.getError();
			}
		}
		if( objectType->kind == Type::Kind::Interface ) {
			InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( objectType );
			std::vector<InterfaceType*> typesToCheck;
			typesToCheck.push_back( interfaceType.get() );
			while( typesToCheck.empty() == false ) {
				InterfaceType* currentInterface = typesToCheck.back();
				typesToCheck.pop_back();
				for( MethodInfo& methodInformation : currentInterface->methods ) {
					if( methodInformation.name == expression.member && methodInformation.isProperty ) {
						this->rejectPropertyAssignment( expression );
						FunctionTypeSharedPointer functionType = std::dynamic_pointer_cast<FunctionType>( methodInformation.type );
						if( functionType ) {
							return functionType->returnType;
						}
					}
				}
				for( TypeSharedPointer& parentInterfaceType : currentInterface->parentInterfaces ) {
					if( parentInterfaceType && parentInterfaceType->kind == Type::Kind::Interface ) {
						typesToCheck.push_back( std::static_pointer_cast<InterfaceType>( parentInterfaceType ).get() );
					}
				}
			}
		}
		if( objectType->kind == Type::Kind::Optional ) {
			OptionalTypeSharedPointer optionalType = std::static_pointer_cast<OptionalType>( objectType );
			if( optionalType->inner ) {
				ast::nodes::MemberAccessExpression unwrappedExpression = expression;
				TypeSharedPointer savedObjectType = objectType;
				TypeSharedPointer innerResult = nullptr;
				if( optionalType->inner->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( optionalType->inner );
					FieldInfo* fieldInformation = classType->findField( expression.member );
					if( fieldInformation ) {
						return fieldInformation->type;
					}
					MethodInfo* methodInformation = classType->findMethod( expression.member );
					if( methodInformation && methodInformation->isProperty ) {
						this->rejectPropertyAssignment( expression );
						FunctionTypeSharedPointer functionType = std::dynamic_pointer_cast<FunctionType>( methodInformation->type );
						if( functionType ) {
							return functionType->returnType;
						}
					}
				}
				else if( optionalType->inner->kind == Type::Kind::Struct ) {
					StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( optionalType->inner );
					FieldInfo* fieldInformation = structType->findField( expression.member );
					if( fieldInformation ) {
						return fieldInformation->type;
					}
				}
			}
		}
		// Method reference (value position): resolve to Callable<Return, <Params...>>
		{
			TypeSharedPointer methodOwnerType = objectType;
			bool isTypeReceiver = false;
			if( methodOwnerType->kind == Type::Kind::Meta ) {
				MetaTypeSharedPointer metaType = std::static_pointer_cast<MetaType>( methodOwnerType );
				if( metaType->innerType != nullptr ) {
					methodOwnerType = metaType->innerType;
					isTypeReceiver = true;
				}
			}
			else if( expression.object != nullptr && expression.object->kind == ast::Node::Kind::IdentifierExpression ) {
				std::string identifierName = static_cast<ast::nodes::IdentifierExpression&>( *expression.object ).name;
				TypeSharedPointer namedType = this->typeRegistry.lookupType( identifierName );
				if( namedType != nullptr &&
					( namedType->kind == Type::Kind::Class ||
						namedType->kind == Type::Kind::Struct ||
						namedType->kind == Type::Kind::Enum ||
						namedType->kind == Type::Kind::Interface ) ) {
					methodOwnerType = namedType;
					isTypeReceiver = true;
				}
			}
			std::vector<MethodInfo*> methodCandidates;
			if( methodOwnerType->kind == Type::Kind::Class ) {
				ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( methodOwnerType );
				methodCandidates = classType->findAllMethods( expression.member );
				ClassTypeSharedPointer baseWalker = ( classType->baseClass != nullptr && classType->baseClass->kind == Type::Kind::Class )
					? std::static_pointer_cast<ClassType>( classType->baseClass ) : nullptr;
				while( baseWalker != nullptr && methodCandidates.empty() ) {
					methodCandidates = baseWalker->findAllMethods( expression.member );
					baseWalker = ( baseWalker->baseClass != nullptr && baseWalker->baseClass->kind == Type::Kind::Class )
						? std::static_pointer_cast<ClassType>( baseWalker->baseClass ) : nullptr;
				}
			}
			else if( methodOwnerType->kind == Type::Kind::Struct ) {
				methodCandidates = std::static_pointer_cast<StructType>( methodOwnerType )->findAllMethods( expression.member );
			}
			else if( methodOwnerType->kind == Type::Kind::Enum ) {
				methodCandidates = std::static_pointer_cast<EnumType>( methodOwnerType )->findAllMethods( expression.member );
			}
			else if( methodOwnerType->kind == Type::Kind::Interface ) {
				std::vector<InterfaceType*> interfacesToCheck;
				interfacesToCheck.push_back( std::static_pointer_cast<InterfaceType>( methodOwnerType ).get() );
				std::vector<InterfaceType*> checkedInterfaces;
				while( interfacesToCheck.empty() == false ) {
					InterfaceType* currentInterface = interfacesToCheck.back();
					interfacesToCheck.pop_back();
					if( std::find( checkedInterfaces.begin(), checkedInterfaces.end(), currentInterface ) != checkedInterfaces.end() ) {
						continue;
					}
					checkedInterfaces.push_back( currentInterface );
					std::vector<MethodInfo*> interfaceMethods = currentInterface->findAllMethods( expression.member );
					methodCandidates.insert( methodCandidates.end(), interfaceMethods.begin(), interfaceMethods.end() );
					for( TypeSharedPointer& parentInterfaceType : currentInterface->parentInterfaces ) {
						if( parentInterfaceType != nullptr && parentInterfaceType->kind == Type::Kind::Interface ) {
							interfacesToCheck.push_back( std::static_pointer_cast<InterfaceType>( parentInterfaceType ).get() );
						}
					}
				}
			}
			if( methodCandidates.empty() == false ) {
				std::function<TypeSharedPointer( MethodInfo* )> makeCallableType = [&]( MethodInfo* methodInformation ) -> TypeSharedPointer {
					FunctionTypeSharedPointer functionType = std::dynamic_pointer_cast<FunctionType>( methodInformation->type );
					if( functionType == nullptr ) {
						return this->typeRegistry.getError();
					}
					std::vector<TypeSharedPointer> parameterTypes = functionType->parameterTypes;
					return this->typeRegistry.makeCallable( functionType->returnType, parameterTypes );
				};
				std::vector<MethodInfo*> filtered;
				for( MethodInfo* candidate : methodCandidates ) {
					if( candidate->isProperty ) {
						continue;
					}
					if( isTypeReceiver == true && candidate->isStatic == false ) {
						continue;
					}
					filtered.push_back( candidate );
				}
				if( filtered.empty() && isTypeReceiver == true ) {
					std::string staticError = fmt::format( "cannot access non-static method \"{}\" on type \"{}\" without an instance", expression.member, methodOwnerType->toString() );
					this->diagnostic.error( expression.source, staticError );
					return this->typeRegistry.getError();
				}
				CallableTypeSharedPointer expectedCallable = nullptr;
				if( this->expectedTypeHint != nullptr && this->expectedTypeHint->kind == Type::Kind::Callable ) {
					expectedCallable = std::static_pointer_cast<CallableType>( this->expectedTypeHint );
				}
				std::function<TypeSharedPointer( MethodInfo* selected )> commitSelection = [&]( MethodInfo* selected ) -> TypeSharedPointer {
					expression.isMethodReference = true;
					expression.methodReferenceIsStatic = selected->isStatic;
					expression.methodReferenceOwnerQualifiedName = methodOwnerType->qualified.empty() == false ? methodOwnerType->qualified : methodOwnerType->name;
					expression.resolvedMemberSymbol = std::make_shared<Symbol>(
						selected->name,
						Symbol::Kind::Function,
						expression.memberSource ? expression.memberSource : expression.source,
						selected->type
					);
					return makeCallableType( selected );
				};
				if( filtered.size() == 1 ) {
					MethodInfo* selected = filtered[0];
					TypeSharedPointer selectedType = makeCallableType( selected );
					if( expectedCallable != nullptr && selectedType->kind == Type::Kind::Callable ) {
						if( this->typeRegistry.isAssignable( expectedCallable, selectedType ) == false ) {
							std::string signatureMismatchError = fmt::format(
								"method reference \"{}\" on type \"{}\" has signature \"{}\", which does not match expected \"{}\"",
								expression.member, methodOwnerType->toString(), selectedType->toString(), expectedCallable->toString()
							);
							this->diagnostic.error( expression.source, signatureMismatchError );
							return this->typeRegistry.getError();
						}
					}
					return commitSelection( selected );
				}
				if( expectedCallable != nullptr ) {
					MethodInfo* matched = nullptr;
					int matchCount = 0;
					for( MethodInfo* candidate : filtered ) {
						TypeSharedPointer candidateType = makeCallableType( candidate );
						if( candidateType->kind != Type::Kind::Callable ) {
							continue;
						}
						CallableTypeSharedPointer candidateCallable = std::static_pointer_cast<CallableType>( candidateType );
						if( candidateCallable->parameterTypes.size() != expectedCallable->parameterTypes.size() ) {
							continue;
						}
						if( this->typeRegistry.isAssignable( expectedCallable, candidateType ) == false ) {
							continue;
						}
						matched = candidate;
						matchCount++;
					}
					if( matchCount == 1 && matched != nullptr ) {
						return commitSelection( matched );
					}
					if( matchCount == 0 ) {
						std::string noOverloadError = fmt::format(
							"no overload of method \"{}\" on type \"{}\" matches expected \"{}\"",
							expression.member, methodOwnerType->toString(), expectedCallable->toString()
						);
						this->diagnostic.error( expression.source, noOverloadError );
						return this->typeRegistry.getError();
					}
				}
				std::string ambiguousError = fmt::format( "ambiguous method reference \"{}\" on type \"{}\"", expression.member, methodOwnerType->toString() );
				this->diagnostic.error( expression.source, ambiguousError );
				return this->typeRegistry.getError();
			}
		}
		std::string noMemberErrorMessage = fmt::format( "no member \"{}\" in type \"{}\"", expression.member, objectType->toString() );
		this->diagnostic.error( expression.source, noMemberErrorMessage );
		return this->typeRegistry.getError();
	}
	
	TypeSharedPointer Analyzer::analyzeMethodCallExpression( ast::nodes::MethodCallExpression& expression ) {
		TypeSharedPointer objectType = this->analyzeExpression( expression.object );
		if( objectType == nullptr || objectType->isError() ) {
			return this->typeRegistry.getError();
		}
		if( this->isReservedMetadataName( expression.method ) ) {
			std::string metadataCallableErrorMessage = fmt::format( "metadata fields are not callable \"{}\"", expression.method );
			this->diagnostic.error( expression.source, metadataCallableErrorMessage );
			return this->typeRegistry.getError();
		}
		for( ast::nodes::ExpressionSharedPointer& argumentExpression : expression.arguments ) {
			this->analyzeExpression( argumentExpression );
		}
		for( ast::nodes::KeywordArgument& kwarg : expression.keywordArguments ) {
			this->analyzeExpression( kwarg.value );
		}
		TypeSharedPointer resolvedObjectType = objectType;
		if( resolvedObjectType->kind == Type::Kind::Optional ) {
			OptionalTypeSharedPointer optionalType = std::static_pointer_cast<OptionalType>( resolvedObjectType );
			resolvedObjectType = optionalType->inner;
		}
		if( resolvedObjectType->kind == Type::Kind::Class ) {
			ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( resolvedObjectType );
			bool isStaticCall = ( expression.object->resolvedSymbol == nullptr &&
				expression.object->kind == ast::Node::Kind::IdentifierExpression );
			std::vector<MethodInfo*> allMethodCandidates = classType->findAllMethods( expression.method );
			if( allMethodCandidates.empty() ) {
				ClassTypeSharedPointer baseWalker = ( classType->baseClass != nullptr && classType->baseClass->kind == Type::Kind::Class )
					? std::static_pointer_cast<ClassType>( classType->baseClass ) : nullptr;
				while( baseWalker != nullptr && allMethodCandidates.empty() ) {
					allMethodCandidates = baseWalker->findAllMethods( expression.method );
					if( allMethodCandidates.empty() ) {
						baseWalker = ( baseWalker->baseClass != nullptr && baseWalker->baseClass->kind == Type::Kind::Class )
							? std::static_pointer_cast<ClassType>( baseWalker->baseClass ) : nullptr;
					}
				}
			}
			if( allMethodCandidates.empty() ) {
				if( expression.method == qualname::classes::object::methods::ToString ) {
					TypeSharedPointer stringReturnType = this->typeRegistry.lookupType( qualname::classes::string::Name );
					return stringReturnType != nullptr ? stringReturnType : this->typeRegistry.getError();
				}
				if( expression.method == qualname::classes::object::methods::HashCode ) {
					TypeSharedPointer intReturnType = this->typeRegistry.lookupType( qualname::classes::Int::Name );
					return intReturnType != nullptr ? intReturnType : this->typeRegistry.getError();
				}
				FieldInfo* callableFieldInformation = nullptr;
				ClassTypeSharedPointer callableFieldWalker = classType;
				while( callableFieldWalker != nullptr && callableFieldInformation == nullptr ) {
					FieldInfo* candidateFieldInformation = callableFieldWalker->findField( expression.method );
					if( candidateFieldInformation != nullptr && candidateFieldInformation->type != nullptr &&
						( candidateFieldInformation->type->kind == Type::Kind::Function ||
						  candidateFieldInformation->type->kind == Type::Kind::Callable ) ) {
						callableFieldInformation = candidateFieldInformation;
					}
					else {
						callableFieldWalker = ( callableFieldWalker->baseClass != nullptr && callableFieldWalker->baseClass->kind == Type::Kind::Class )
							? std::static_pointer_cast<ClassType>( callableFieldWalker->baseClass ) : nullptr;
					}
				}
				if( callableFieldInformation != nullptr ) {
					if( callableFieldInformation->type->kind == Type::Kind::Function ) {
						return std::static_pointer_cast<FunctionType>( callableFieldInformation->type )->returnType;
					}
					return std::static_pointer_cast<CallableType>( callableFieldInformation->type )->returnType;
				}
				bool isCodegenIntrinsic = (
					expression.method == qualname::classes::string::methods::CharCodeAt ||
					expression.method == qualname::classes::string::methods::CharAt ||
					expression.method == qualname::classes::string::methods::Substring ||
					expression.method == qualname::classes::string::methods::IndexOf ||
					expression.method == qualname::classes::string::methods::Concat ||
					expression.method == qualname::interfaces::equatable::methods::Equals
				);
				bool isGenericTemplate = ( classType->name.find( '<' ) != std::string::npos ||
					classType->genericParameters.empty() == false );
				if( isCodegenIntrinsic == false &&
					isGenericTemplate == false &&
					classType->methods.empty() == false ) {
					std::string noMethodErrorMessage = fmt::format( "no method \"{}\" in class \"{}\"", expression.method, classType->name );
					this->diagnostic.error( expression.source, noMethodErrorMessage );
					return this->typeRegistry.getError();
				}
			}
			std::vector<MethodInfo*> filteredCandidates;
			for( MethodInfo* candidate : allMethodCandidates ) {
				if( candidate->isStatic == isStaticCall ) {
					filteredCandidates.push_back( candidate );
				}
			}
			if( filteredCandidates.empty() && allMethodCandidates.empty() == false ) {
				if( isStaticCall ) {
					std::string staticErrorMessage = fmt::format( "method \"{}\" is not static in class \"{}\"", expression.method, classType->name );
					this->diagnostic.error( expression.source, staticErrorMessage );
				}
				else {
					std::string instanceErrorMessage = fmt::format( "cannot call static method \"{}\" on an instance of \"{}\" — use \"{}.{}(...)\" instead",
						expression.method, classType->name, classType->name, expression.method );
					this->diagnostic.error( expression.source, instanceErrorMessage );
				}
				filteredCandidates = allMethodCandidates;
			}
			MethodInfo* methodInformation = nullptr;
			if( filteredCandidates.size() == 1 ) {
				methodInformation = filteredCandidates[0];
			}
			else if( filteredCandidates.size() > 1 ) {
				size_t argumentCount = expression.arguments.size();
				int bestScore = -1;
				MethodInfo* bestMethod = nullptr;
				bool bestIsExactArity = false;
				for( MethodInfo* candidate : filteredCandidates ) {
					if( candidate->type == nullptr || candidate->type->kind != Type::Kind::Function ) {
						continue;
					}
					FunctionTypeSharedPointer candidateFunction = std::static_pointer_cast<FunctionType>( candidate->type );
					size_t candidateFixedParamCount;
					if( candidateFunction->variadicParameterIndex >= 0 ) {
						candidateFixedParamCount = static_cast<size_t>( candidateFunction->variadicParameterIndex );
					}
					else if( candidateFunction->keywordParameterIndex >= 0 ) {
						candidateFixedParamCount = static_cast<size_t>( candidateFunction->keywordParameterIndex );
					}
					else {
						candidateFixedParamCount = candidateFunction->parameterTypes.size();
					}
					if( argumentCount < candidateFixedParamCount ) {
						continue;
					}
					if( argumentCount > candidateFixedParamCount && candidateFunction->variadicParameterIndex < 0 && candidateFunction->isVariadic == false ) {
						continue;
					}
					int score = 0;
					bool compatible = true;
					for( size_t paramIndex = 0; paramIndex < candidateFixedParamCount && paramIndex < argumentCount; paramIndex++ ) {
						TypeSharedPointer argumentType = expression.arguments[paramIndex]->semanticType;
						if( argumentType == nullptr || argumentType->isError() ) {
							continue;
						}
						TypeSharedPointer paramType = candidateFunction->parameterTypes[paramIndex];
						if( classType->typeSubstitutions.empty() == false && substitutionMapIsSelfReferential( classType->typeSubstitutions ) == false ) {
							paramType = this->substituteGenericParameters( paramType, classType->typeSubstitutions );
						}
						if( paramType->toString() == argumentType->toString() ) {
							score += 2;
						}
						else if( this->isExpectedTypeCompatibleWithArgument( paramType, expression.arguments[paramIndex], argumentType ) ) {
							score += 1;
						}
						else {
							compatible = false;
							break;
						}
					}
					if( compatible == false ) {
						continue;
					}
					bool candidateIsExactArity = ( candidateFunction->variadicParameterIndex < 0 && candidateFunction->isVariadic == false && argumentCount == candidateFunction->parameterTypes.size() );
					if( score > bestScore ) {
						bestScore = score;
						bestMethod = candidate;
						bestIsExactArity = candidateIsExactArity;
					}
					else if( score == bestScore && bestMethod != nullptr ) {
						if( candidateIsExactArity && bestIsExactArity == false ) {
							bestMethod = candidate;
							bestIsExactArity = candidateIsExactArity;
						}
					}
				}
				if( bestMethod != nullptr ) {
					methodInformation = bestMethod;
				}
				else if( filteredCandidates.empty() == false ) {
					methodInformation = filteredCandidates[0];
				}
			}
			if( methodInformation != nullptr && this->rejectPropertyCall( *methodInformation, expression.method, expression.source ) ) {
				return this->typeRegistry.getError();
			}
			if( methodInformation != nullptr && methodInformation->type != nullptr && methodInformation->type->kind == Type::Kind::Function ) {
				FunctionTypeSharedPointer functionType = std::static_pointer_cast<FunctionType>( methodInformation->type );
				TypeSharedPointer returnType = functionType->returnType;
				lookup::SourceSharedPointer memberSource = expression.memberSource ? expression.memberSource : expression.source;
				SymbolSharedPointer methodSymbol = std::make_shared<Symbol>( expression.method, Symbol::Kind::Function, memberSource, methodInformation->type );
				expression.resolvedMemberSymbol = methodSymbol;
				expression.resolvedSymbol = methodSymbol;
				std::unordered_map<std::string, TypeSharedPointer> genericSubstitutionMap;
				if( functionType->genericParameterNames.empty() == false && expression.typeArguments.empty() == false ) {
					if( expression.typeArguments.size() != functionType->genericParameterNames.size() ) {
						std::string countErrorMessage = fmt::format( "generic method \"{}\" expects {} type argument(s) but {} provided",
							expression.method, functionType->genericParameterNames.size(), expression.typeArguments.size() );
						this->diagnostic.error( expression.source, countErrorMessage );
						return this->typeRegistry.getError();
					}
					for( size_t genericIndex = 0; genericIndex < functionType->genericParameterNames.size() && genericIndex < expression.typeArguments.size(); genericIndex++ ) {
						TypeSharedPointer resolvedTypeArg = this->resolveType( expression.typeArguments[genericIndex] );
						if( resolvedTypeArg != nullptr ) {
							genericSubstitutionMap[functionType->genericParameterNames[genericIndex]] = resolvedTypeArg;
						}
					}
				}
				else if( functionType->genericParameterNames.empty() == false && expression.typeArguments.empty() ) {
					bool allCoveredByClass = true;
					for( const std::string& genericName : functionType->genericParameterNames ) {
						if( classType->typeSubstitutions.find( genericName ) == classType->typeSubstitutions.end() ) {
							allCoveredByClass = false;
							break;
						}
					}
					if( allCoveredByClass == false ) {
						std::string genericErrorMessage = fmt::format( "generic method \"{}\" requires explicit type arguments: {}.{}<{}>(…)",
							expression.method, classType->name, expression.method, fmt::join( functionType->genericParameterNames, ", " ) );
						this->diagnostic.error( expression.source, genericErrorMessage );
						return this->typeRegistry.getError();
					}
				}
				std::unordered_map<std::string, TypeSharedPointer> fullSubstitutionMap = genericSubstitutionMap;
				if( classType->typeSubstitutions.empty() == false && substitutionMapIsSelfReferential( classType->typeSubstitutions ) == false ) {
					for( std::unordered_map<std::string, TypeSharedPointer>::const_iterator classSubIterator = classType->typeSubstitutions.begin();
						 classSubIterator != classType->typeSubstitutions.end(); ++classSubIterator ) {
						if( fullSubstitutionMap.find( classSubIterator->first ) == fullSubstitutionMap.end() ) {
							fullSubstitutionMap[classSubIterator->first] = classSubIterator->second;
						}
					}
				}
				size_t methodFixedParamCount;
				if( functionType->variadicParameterIndex >= 0 ) {
					methodFixedParamCount = static_cast<size_t>( functionType->variadicParameterIndex );
				}
				else if( functionType->keywordParameterIndex >= 0 ) {
					methodFixedParamCount = static_cast<size_t>( functionType->keywordParameterIndex );
				}
				else {
					methodFixedParamCount = functionType->parameterTypes.size();
				}
				for( size_t argIndex = 0; argIndex < methodFixedParamCount && argIndex < expression.arguments.size(); argIndex++ ) {
					TypeSharedPointer expectedType = functionType->parameterTypes[argIndex];
					if( expectedType && ( expectedType->name.find( qualname::classes::args::Prefix ) == 0 ||
						expectedType->name == qualname::classes::kwargs::Name ||
						expectedType->kind == Type::Kind::Array ) ) {
						break;
					}
					TypeSharedPointer argumentType = expression.arguments[argIndex]->semanticType;
					if( fullSubstitutionMap.empty() == false ) {
						expectedType = this->substituteGenericParameters( expectedType, fullSubstitutionMap );
					}
					if( expectedType != nullptr && expectedType->kind == Type::Kind::Callable ) {
						TypeSharedPointer savedExpectedTypeHint = this->expectedTypeHint;
						this->expectedTypeHint = expectedType;
						argumentType = this->analyzeExpression( expression.arguments[argIndex] );
						this->expectedTypeHint = savedExpectedTypeHint;
					}
					if( argumentType && expectedType &&
						this->isExpectedTypeCompatibleWithArgument( expectedType, expression.arguments[argIndex], argumentType ) == false ) {
						std::string argumentMismatchErrorMessage = fmt::format( "argument type mismatch: expected \"{}\" but found \"{}\"",
							expectedType->toString(), argumentType->toString() );
						this->diagnostic.error( expression.arguments[argIndex]->source, argumentMismatchErrorMessage );
					}
				}
				if( fullSubstitutionMap.empty() == false ) {
					returnType = this->substituteGenericParameters( returnType, fullSubstitutionMap );
				}
				else if( genericSubstitutionMap.empty() == false ) {
					returnType = this->substituteGenericParameters( returnType, genericSubstitutionMap );
				}
				if( returnType && returnType->kind == Type::Kind::GenericParameter ) {
					GenericParameterTypeSharedPointer genericParameter = std::static_pointer_cast<GenericParameterType>( returnType );
					std::unordered_map<std::string,TypeSharedPointer>::iterator substitutionIterator = classType->typeSubstitutions.find( genericParameter->name );
					if( substitutionIterator != classType->typeSubstitutions.end() ) {
						return substitutionIterator->second;
					}
				}
				return returnType;
			}
		}
		else if( resolvedObjectType->kind == Type::Kind::Struct ) {
			StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( resolvedObjectType );
			std::vector<MethodInfo*> structMethodCandidates = structType->findAllMethods( expression.method );
			if( structMethodCandidates.size() == 1 && structMethodCandidates[0]->type && structMethodCandidates[0]->type->kind == Type::Kind::Function ) {
				if( this->rejectPropertyCall( *structMethodCandidates[0], expression.method, expression.source ) ) {
					return this->typeRegistry.getError();
				}
				return std::static_pointer_cast<FunctionType>( structMethodCandidates[0]->type )->returnType;
			}
			else if( structMethodCandidates.size() > 1 ) {
				size_t argumentCount = expression.arguments.size();
				int bestScore = -1;
				MethodInfo* bestMethod = nullptr;
				for( MethodInfo* candidate : structMethodCandidates ) {
					if( candidate->type == nullptr || candidate->type->kind != Type::Kind::Function ) {
						continue;
					}
					FunctionTypeSharedPointer candidateFunction = std::static_pointer_cast<FunctionType>( candidate->type );
					size_t candidateFixedParamCount = candidateFunction->parameterTypes.size();
					if( candidateFunction->variadicParameterIndex >= 0 ) {
						candidateFixedParamCount = static_cast<size_t>( candidateFunction->variadicParameterIndex );
					}
					else if( candidateFunction->keywordParameterIndex >= 0 ) {
						candidateFixedParamCount = static_cast<size_t>( candidateFunction->keywordParameterIndex );
					}
					if( argumentCount < candidateFixedParamCount ) {
						continue;
					}
					if( argumentCount > candidateFixedParamCount && candidateFunction->variadicParameterIndex < 0 && candidateFunction->isVariadic == false ) {
						continue;
					}
					int score = 0;
					bool compatible = true;
					for( size_t paramIndex = 0; paramIndex < candidateFixedParamCount && paramIndex < argumentCount; paramIndex++ ) {
						TypeSharedPointer argumentType = expression.arguments[paramIndex]->semanticType;
						if( argumentType == nullptr || argumentType->isError() ) {
							continue;
						}
						if( candidateFunction->parameterTypes[paramIndex]->toString() == argumentType->toString() ) {
							score += 2;
						}
						else if( this->isExpectedTypeCompatibleWithArgument( candidateFunction->parameterTypes[paramIndex], expression.arguments[paramIndex], argumentType ) ) {
							score += 1;
						}
						else {
							compatible = false;
							break;
						}
					}
					if( compatible == false ) {
						continue;
					}
					if( score > bestScore ) {
						bestScore = score;
						bestMethod = candidate;
					}
				}
				if( bestMethod != nullptr && bestMethod->type && bestMethod->type->kind == Type::Kind::Function ) {
					if( this->rejectPropertyCall( *bestMethod, expression.method, expression.source ) ) {
						return this->typeRegistry.getError();
					}
					return std::static_pointer_cast<FunctionType>( bestMethod->type )->returnType;
				}
			}
			if( structMethodCandidates.empty() == false && structMethodCandidates[0]->type && structMethodCandidates[0]->type->kind == Type::Kind::Function ) {
				if( this->rejectPropertyCall( *structMethodCandidates[0], expression.method, expression.source ) ) {
					return this->typeRegistry.getError();
				}
				return std::static_pointer_cast<FunctionType>( structMethodCandidates[0]->type )->returnType;
			}
		}
		else if( resolvedObjectType->kind == Type::Kind::Enum ) {
			EnumTypeSharedPointer enumType = std::static_pointer_cast<EnumType>( resolvedObjectType );
			std::vector<MethodInfo>::iterator methodIterator = std::find_if(
				enumType->methods.begin(),
				enumType->methods.end(),
				[&]( const MethodInfo& methodInformation ) {
					return methodInformation.name == expression.method;
				}
			);
			if( methodIterator != enumType->methods.end() && methodIterator->type != nullptr &&
				methodIterator->type->kind == Type::Kind::Function ) {
				if( this->rejectPropertyCall( *methodIterator, expression.method, expression.source ) ) {
					return this->typeRegistry.getError();
				}
				return std::static_pointer_cast<FunctionType>( methodIterator->type )->returnType;
			}
			for( EnumVariantInfo& variantInformation : enumType->variants ) {
				std::vector<MethodInfo>::iterator variantMethodIterator = std::find_if(
					variantInformation.methods.begin(),
					variantInformation.methods.end(),
					[&]( const MethodInfo& methodInformation ) {
						return methodInformation.name == expression.method;
					}
				);
				if( variantMethodIterator != variantInformation.methods.end() && variantMethodIterator->type != nullptr &&
					variantMethodIterator->type->kind == Type::Kind::Function ) {
					if( this->rejectPropertyCall( *variantMethodIterator, expression.method, expression.source ) ) {
						return this->typeRegistry.getError();
					}
					return std::static_pointer_cast<FunctionType>( variantMethodIterator->type )->returnType;
				}
			}
		}
		else if( resolvedObjectType->kind == Type::Kind::GenericParameter ) {
			GenericParameterTypeSharedPointer genericParamType =
				std::static_pointer_cast<GenericParameterType>( resolvedObjectType );
			for( const TypeSharedPointer& constraint : genericParamType->constraints ) {
				if( constraint == nullptr || constraint->kind != Type::Kind::Interface ) {
					continue;
				}
				InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( constraint );
				std::vector<InterfaceType*> typesToCheck;
				typesToCheck.push_back( interfaceType.get() );
				while( typesToCheck.empty() == false ) {
					InterfaceType* currentInterface = typesToCheck.back();
					typesToCheck.pop_back();
					for( MethodInfo& methodInformation : currentInterface->methods ) {
						if( methodInformation.name == expression.method && methodInformation.type && methodInformation.type->kind == Type::Kind::Function ) {
							if( this->rejectPropertyCall( methodInformation, expression.method, expression.source ) ) {
								return this->typeRegistry.getError();
							}
							FunctionTypeSharedPointer functionType = std::static_pointer_cast<FunctionType>( methodInformation.type );
							return functionType->returnType;
						}
					}
					for( TypeSharedPointer& parentInterfaceType : currentInterface->parentInterfaces ) {
						if( parentInterfaceType && parentInterfaceType->kind == Type::Kind::Interface ) {
							typesToCheck.push_back( std::static_pointer_cast<InterfaceType>( parentInterfaceType ).get() );
						}
					}
				}
			}
		}
		else if( resolvedObjectType->kind == Type::Kind::Interface ) {
			InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( resolvedObjectType );
			std::vector<InterfaceType*> typesToCheck;
			typesToCheck.push_back( interfaceType.get() );
			while( typesToCheck.empty() == false ) {
				InterfaceType* currentInterface = typesToCheck.back();
				typesToCheck.pop_back();
				for( MethodInfo& methodInformation : currentInterface->methods ) {
					if( methodInformation.name == expression.method && methodInformation.type && methodInformation.type->kind == Type::Kind::Function ) {
						if( this->rejectPropertyCall( methodInformation, expression.method, expression.source ) ) {
							return this->typeRegistry.getError();
						}
						return std::static_pointer_cast<FunctionType>( methodInformation.type )->returnType;
					}
				}
				for( TypeSharedPointer& parentInterfaceType : currentInterface->parentInterfaces ) {
					if( parentInterfaceType && parentInterfaceType->kind == Type::Kind::Interface ) {
						typesToCheck.push_back( std::static_pointer_cast<InterfaceType>( parentInterfaceType ).get() );
					}
				}
			}
		}
		else if( resolvedObjectType->kind == Type::Kind::None ) {
			TypeSharedPointer noneTypeResolved = this->typeRegistry.lookupType( qualname::classes::nonetype::Name );
			if( noneTypeResolved != nullptr && noneTypeResolved->kind == Type::Kind::Class ) {
				ClassTypeSharedPointer noneClassType = std::static_pointer_cast<ClassType>( noneTypeResolved );
				MethodInfo* methodInformation = noneClassType->findMethod( expression.method );
				if( methodInformation != nullptr && methodInformation->type != nullptr && methodInformation->type->kind == Type::Kind::Function ) {
					if( this->rejectPropertyCall( *methodInformation, expression.method, expression.source ) ) {
						return this->typeRegistry.getError();
					}
					return std::static_pointer_cast<FunctionType>( methodInformation->type )->returnType;
				}
			}
		}
		return this->typeRegistry.getError();
	}
	
	void Analyzer::analyzeReturnStatement( ast::nodes::ReturnStatement& statement ) {
		if( this->currentScope->isInsideFunction() == false ) {
			this->diagnostic.error( statement.source, "\"return\" outside of function" );
			return;
		}
		if( statement.value ) {
			TypeSharedPointer savedExpectedTypeHint = this->expectedTypeHint;
			this->expectedTypeHint = this->currentReturnType;
			TypeSharedPointer valueType = this->analyzeExpression( statement.value );
			this->expectedTypeHint = savedExpectedTypeHint;
			if( this->currentReturnType && this->currentReturnType->isVoid() ) {
				this->diagnostic.error( statement.source, "cannot return a value from a function with return type \"Void\"" );
			}
			else if( this->isRejectedCallableConversion( this->currentReturnType, statement.value, valueType ) ) {
				std::string callableReturnErrorMessage = fmt::format( "cannot return runtime function value of type \"{}\" as Callable \"{}\": only compile-time function symbols, lambdas, and method references can convert to Callable", valueType->toString(), this->currentReturnType->toString() );
				this->diagnostic.error( statement.source, callableReturnErrorMessage );
			}
			else if( this->currentReturnType && valueType &&
				this->isExpectedTypeCompatibleWithArgument( this->currentReturnType, statement.value, valueType ) == false ) {
				std::string returnTypeMismatchErrorMessage = fmt::format( "return type mismatch: expected \"{}\" but found \"{}\"", this->currentReturnType->toString(), valueType->toString() );
				this->diagnostic.error( statement.source, returnTypeMismatchErrorMessage );
			}
		}
		else if( this->currentReturnType && this->currentReturnType->isVoid() == false ) {
			std::string expectedReturnValueErrorMessage = fmt::format( "function expects return value of type \"{}\"", this->currentReturnType->toString() );
			this->diagnostic.error( statement.source, expectedReturnValueErrorMessage );
		}
	}
	
	void Analyzer::analyzeStatement( ast::nodes::StatementSharedPointer& statement ) {
		if( statement == nullptr ) {
			return;
		}
		switch( statement->kind ) {
			case ast::Node::Kind::VariableStatement:
				this->analyzeVariableStatement( static_cast<ast::nodes::VariableStatement&>( *statement ) );
				break;
			case ast::Node::Kind::AssignmentStatement:
				this->analyzeAssignStatement( static_cast<ast::nodes::AssignStatement&>( *statement ) );
				break;
			case ast::Node::Kind::ReturnStatement:
				this->analyzeReturnStatement( static_cast<ast::nodes::ReturnStatement&>( *statement ) );
				break;
			case ast::Node::Kind::IfStatement:
				this->analyzeIfStatement( static_cast<ast::nodes::IfStatement&>( *statement ) );
				break;
			case ast::Node::Kind::MatchStatement:
				this->analyzeMatchStatement( static_cast<ast::nodes::MatchStatement&>( *statement ) );
				break;
			case ast::Node::Kind::SwitchStatement: {
				ast::nodes::SwitchStatement& switchStatement = static_cast<ast::nodes::SwitchStatement&>( *statement );
				this->analyzeExpression( switchStatement.subject );
				for( ast::nodes::SwitchCaseNodeSharedPointer& switchCase : switchStatement.cases ) {
					if( switchCase->pattern ) {
						this->analyzeExpression( switchCase->pattern );
					}
					this->pushScope( Scope::Kind::Switch );
					for( ast::nodes::StatementSharedPointer& caseStatement : switchCase->body ) {
						this->analyzeStatement( caseStatement );
					}
					this->popScope();
				}
				break;
			}
			case ast::Node::Kind::ForStatement:
				this->analyzeForStatement( static_cast<ast::nodes::ForStatement&>( *statement ) );
				break;
			case ast::Node::Kind::WhileStatement:
				this->analyzeWhileStatement( static_cast<ast::nodes::WhileStatement&>( *statement ) );
				break;
			case ast::Node::Kind::UnsafeBlock:
				this->analyzeUnsafeBlockStatement( static_cast<ast::nodes::UnsafeBlockStatement&>( *statement ) );
				break;
			case ast::Node::Kind::BlockStatement: {
				ast::nodes::BlockStatement& blockStatement = static_cast<ast::nodes::BlockStatement&>( *statement );
				this->pushScope( Scope::Kind::Block );
				for( ast::nodes::StatementSharedPointer& bodyStatement : blockStatement.statements ) {
					this->analyzeStatement( bodyStatement );
				}
				this->popScope();
				break;
			}
			case ast::Node::Kind::ExpressionStatement: {
				ast::nodes::ExpressionStatement& expressionStatement = static_cast<ast::nodes::ExpressionStatement&>( *statement );
				this->analyzeExpression( expressionStatement.expression );
				break;
			}
			case ast::Node::Kind::BreakStatement:
				if( this->currentScope->isInsideLoop() == false ) {
					this->diagnostic.error( statement->source, "\"break\" outside of loop or switch" );
				}
				break;
			case ast::Node::Kind::ContinueStatement:
				if( this->currentScope->isInsideLoop() == false ) {
					this->diagnostic.error( statement->source, "\"continue\" outside of loop" );
				}
				break;
			case ast::Node::Kind::PassStatement:
				break;
			case ast::Node::Kind::InlineAssemblyStatement:
				break;
			case ast::Node::Kind::DeferStatement: {
				ast::nodes::DeferStatement& deferStatement = static_cast<ast::nodes::DeferStatement&>( *statement );
				this->analyzeStatement( deferStatement.body );
				break;
			}
			case ast::Node::Kind::DeleteStatement: {
				ast::nodes::DeleteStatement& deleteStatement = static_cast<ast::nodes::DeleteStatement&>( *statement );
				this->analyzeExpression( deleteStatement.expression );
				break;
			}
			case ast::Node::Kind::TryCatchStatement: {
				ast::nodes::TryCatchStatement& tryCatchStatement = static_cast<ast::nodes::TryCatchStatement&>( *statement );
				bool savedTryState = this->isInsideTryBlock;
				this->isInsideTryBlock = true;
				for( ast::nodes::StatementSharedPointer& tryStatement : tryCatchStatement.tryBody ) {
					this->analyzeStatement( tryStatement );
				}
				this->isInsideTryBlock = savedTryState;
				for( ast::nodes::ExceptionClause& exceptClause : tryCatchStatement.exceptionClauses ) {
					this->pushScope( Scope::Kind::Block );
					for( ast::nodes::TypeNodeSharedPointer& exceptionTypeNode : exceptClause.exceptionTypes ) {
						this->resolveType( exceptionTypeNode );
					}
					if( exceptClause.variableName.empty() == false ) {
						TypeSharedPointer exceptionVariableType = this->typeRegistry.getString();
						if( exceptClause.exceptionTypes.empty() == false ) {
							TypeSharedPointer resolvedExceptionType = this->resolveType( exceptClause.exceptionTypes[0] );
							if( resolvedExceptionType ) {
								exceptionVariableType = resolvedExceptionType;
							}
						}
						SymbolSharedPointer exceptionSymbol = std::make_shared<Symbol>( exceptClause.variableName, Symbol::Kind::Variable, exceptClause.source, exceptionVariableType );
						exceptionSymbol->isInitialized = true;
						exceptionSymbol->isMutable = false;
						this->currentScope->define( exceptClause.variableName, exceptionSymbol );
					}
					for( ast::nodes::StatementSharedPointer& exceptStatement : exceptClause.body ) {
						this->analyzeStatement( exceptStatement );
					}
					this->popScope();
				}
				for( ast::nodes::StatementSharedPointer& finallyStatement : tryCatchStatement.finallyBody ) {
					this->analyzeStatement( finallyStatement );
				}
				break;
			}
			case ast::Node::Kind::ThrowStatement: {
				ast::nodes::ThrowStatement& throwStatement = static_cast<ast::nodes::ThrowStatement&>( *statement );
				TypeSharedPointer expressionType = this->analyzeExpression( throwStatement.expression );
				if( expressionType && expressionType->isError() == false ) {
					bool isThrowable = false;
					if( expressionType->kind == Type::Kind::String ) {
						isThrowable = true;
					}
					else if( expressionType->kind == Type::Kind::Class ) {
						ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( expressionType );
						this->populateClassMembers( classType );
						for( TypeSharedPointer& interfaceType : classType->interfaces ) {
							if( interfaceType && interfaceType->qualified == qualname::Throwable ) {
								isThrowable = true;
								break;
							}
						}
						TypeSharedPointer baseType = classType->baseClass;
						while( baseType && isThrowable == false && baseType->kind == Type::Kind::Class ) {
							ClassTypeSharedPointer baseClass = std::static_pointer_cast<ClassType>( baseType );
							this->populateClassMembers( baseClass );
							for( TypeSharedPointer& interfaceType : baseClass->interfaces ) {
								if( interfaceType && interfaceType->qualified == qualname::Throwable ) {
									isThrowable = true;
									break;
								}
							}
							baseType = baseClass->baseClass;
						}
						if( isThrowable == false ) {
							std::string notThrowableErrorMessage = fmt::format( "only types implementing Throwable can be raised; \"{}\" does not implement Throwable", expressionType->name );
							this->diagnostic.error( throwStatement.source, notThrowableErrorMessage );
						}
					}
				}
				break;
			}
			default:
				break;
		}
	}
	
	void Analyzer::analyzeStructDeclaration( ast::nodes::StructDeclaration& declaration ) {
		this->validateReservedMetadataName( declaration.name, declaration.source );
		StructTypeSharedPointer structType = std::dynamic_pointer_cast<StructType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Struct, declaration.name, declaration.source, &declaration ) );
		if( structType == nullptr ) {
			return;
		}
		std::unordered_set<std::string> savedCurrentGenericParams = this->currentGenericParameterNames;
		for( ast::nodes::GenericParameterSharedPointer& gp : declaration.genericParameters ) {
			this->currentGenericParameterNames.insert( gp->name );
		}
		for( std::string& traitName : declaration.usedTraits ) {
			TraitTypeSharedPointer traitType = std::dynamic_pointer_cast<TraitType>( this->typeRegistry.lookupType( traitName ) );
			if( traitType == nullptr ) {
				std::string unknownTraitErrorMessage = fmt::format( "unknown trait \"{}\"", traitName );
				this->diagnostic.error( declaration.source, unknownTraitErrorMessage );
				continue;
			}
			if( traitType->astDeclaration ) {
				for( ast::nodes::FieldDeclarationSharedPointer& traitField : traitType->astDeclaration->fields ) {
					bool fieldExists = false;
					for( ast::nodes::FieldDeclarationSharedPointer& structField : declaration.fields ) {
						if( structField->name == traitField->name ) {
							fieldExists = true;
							break;
						}
					}
					if( fieldExists == false ) {
						declaration.fields.push_back( traitField );
					}
				}
				for( ast::nodes::DeclarationSharedPointer& traitMethod : traitType->astDeclaration->methods ) {
					ast::nodes::FunctionDeclaration& traitFunction = static_cast<ast::nodes::FunctionDeclaration&>( *traitMethod );
					bool methodExists = false;
					for( ast::nodes::DeclarationSharedPointer& structMethod : declaration.methods ) {
						if( structMethod->kind == ast::Node::Kind::FunctionDeclaration &&
							static_cast<ast::nodes::FunctionDeclaration&>( *structMethod ).name == traitFunction.name ) {
							methodExists = true;
							break;
						}
					}
					if( methodExists == false ) {
						declaration.methods.push_back( traitMethod );
					}
				}
			}
		}
		this->pushScope( Scope::Kind::Class );
		this->currentScope->classType = structType;
		if( structType->genericParameters.empty() ) {
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
				structType->genericParameters.push_back( std::make_shared<GenericParameterType>( genericParameter->name ) );
			}
		}
		std::unordered_map<std::string, TypeSharedPointer> savedGenericParams;
		for( TypeSharedPointer& parameter : structType->genericParameters ) {
			TypeSharedPointer existing = this->typeRegistry.lookupType( parameter->name );
			if( existing != nullptr ) {
				savedGenericParams[parameter->name] = existing;
			}
			this->typeRegistry.registerType( parameter->name, parameter );
		}
		structType->fields.clear();
		int currentFieldIndex = 0;
		for( ast::nodes::FieldDeclarationSharedPointer& fieldDeclaration : declaration.fields ) {
			this->validateReservedMetadataName( fieldDeclaration->name, fieldDeclaration->source );
			TypeSharedPointer fieldType = this->resolveType( fieldDeclaration->type );
			FieldInfo fieldInformation;
			fieldInformation.name = fieldDeclaration->name;
			fieldInformation.type = fieldType ? fieldType : this->typeRegistry.getError();
			fieldInformation.access = fieldDeclaration->access;
			fieldInformation.isStatic = fieldDeclaration->isStatic;
			fieldInformation.index = currentFieldIndex++;
			structType->fields.push_back( fieldInformation );
			SymbolSharedPointer fieldSymbol = std::make_shared<Symbol>( fieldDeclaration->name, Symbol::Kind::Field, fieldDeclaration->source, fieldInformation.type );
			fieldSymbol->access = fieldDeclaration->access;
			this->currentScope->define( fieldDeclaration->name, fieldSymbol );
		}
		for( ast::nodes::DeclarationSharedPointer& methodDeclaration : declaration.methods ) {
			if ( methodDeclaration->kind != ast::Node::Kind::FunctionDeclaration ) {
				continue;
			}
			ast::nodes::FunctionDeclaration& constructorFunction = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
			if( constructorFunction.name != declaration.name ) {
				continue;
			}
			for( ast::nodes::FunctionParameterSharedPointer& propertyParameter : constructorFunction.parameters ) {
				if( propertyParameter->isProperty == false || propertyParameter->type == nullptr ) {
					continue;
				}
				bool fieldConflict = false;
				for( const FieldInfo& existingField : structType->fields ) {
					if( existingField.name == propertyParameter->name ) {
						fieldConflict = true;
						break;
					}
				}
				if( fieldConflict ) {
					this->diagnostic.error(
						propertyParameter->source,
						fmt::format( "promoted parameter \"{}\" conflicts with an existing field", propertyParameter->name )
					);
					continue;
				}
				TypeSharedPointer propertyType = this->resolveType( propertyParameter->type );
				FieldInfo propertyFieldInformation;
				propertyFieldInformation.name = propertyParameter->name;
				propertyFieldInformation.type = propertyType ? propertyType : this->typeRegistry.getError();
				propertyFieldInformation.access = propertyParameter->propertyAccess;
				propertyFieldInformation.index = currentFieldIndex++;
				structType->fields.push_back( propertyFieldInformation );
				SymbolSharedPointer propertySymbol = std::make_shared<Symbol>( propertyParameter->name, Symbol::Kind::Field, propertyParameter->source, propertyFieldInformation.type );
				propertySymbol->access = propertyParameter->propertyAccess;
				this->currentScope->define( propertyParameter->name, propertySymbol );
			}
		}
		if( declaration.isBuiltin ) {
			for( FieldInfo& fieldInfo : structType->fields ) {
				fieldInfo.isInitialized = true;
				SymbolSharedPointer fieldSymbol = this->currentScope->lookupLocal( fieldInfo.name );
				if( fieldSymbol != nullptr ) {
					fieldSymbol->isInitialized = true;
				}
			}
		}
		else {
			std::unordered_set<std::string> initializedFieldNames;
			for( FieldInfo& existingField : structType->fields ) {
				if( existingField.isInitialized ) {
					initializedFieldNames.insert( existingField.name );
				}
			}
			for( ast::nodes::FieldDeclarationSharedPointer& fieldDeclaration : declaration.fields ) {
				if( fieldDeclaration->defaultValue != nullptr ) {
					initializedFieldNames.insert( fieldDeclaration->name );
				}
			}
			for( ast::nodes::DeclarationSharedPointer& constructorMethod : declaration.methods ) {
				if( constructorMethod->kind == ast::Node::Kind::FunctionDeclaration ) {
					ast::nodes::FunctionDeclaration& constructorFunction = static_cast<ast::nodes::FunctionDeclaration&>( *constructorMethod );
					if( constructorFunction.name == declaration.name ) {
						this->collectConstructorInitializedFields( constructorFunction, initializedFieldNames );
					}
				}
			}
			for( FieldInfo& fieldInfo : structType->fields ) {
				fieldInfo.isInitialized = initializedFieldNames.count( fieldInfo.name ) > 0 || ( fieldInfo.type && fieldInfo.type->kind == Type::Kind::Optional );
				SymbolSharedPointer fieldSymbol = this->currentScope->lookupLocal( fieldInfo.name );
				if( fieldSymbol != nullptr ) {
					fieldSymbol->isInitialized = fieldInfo.isInitialized;
				}
			}
		}
		for( ast::nodes::DeclarationSharedPointer& methodDeclaration : declaration.methods ) {
			if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionMethod = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
				if( functionMethod.isStatic == false ) {
					bool hasSelf = false;
					for( ast::nodes::FunctionParameterSharedPointer& parameter : functionMethod.parameters ) {
						if( parameter->isSelf ) { hasSelf = true; break; }
					}
					if( hasSelf == false ) {
						std::string selfErrorMessage = fmt::format( "non-static method \"{}\" in struct \"{}\" must have \"self\" as first parameter, or be declared \"static\"", functionMethod.name, declaration.name );
						this->diagnostic.error( functionMethod.source, selfErrorMessage );
					}
				}
				else {
					for( ast::nodes::FunctionParameterSharedPointer& parameter : functionMethod.parameters ) {
						if( parameter->isSelf ) {
							std::string selfErrorMessage = fmt::format( "static method \"{}\" in struct \"{}\" must not have \"self\" parameter", functionMethod.name, declaration.name );
							this->diagnostic.error( parameter->source, selfErrorMessage );
							break;
						}
					}
				}
			}
			if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& promotionMethod = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
				if( promotionMethod.name != declaration.name ) {
					this->validateConstructorPromotion( promotionMethod );
				}
			}
			this->analyzeDeclaration( methodDeclaration );
			if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionMethod = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
				std::vector<TypeSharedPointer> methodParameterTypes;
				std::vector<std::string> methodParameterNames;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionMethod.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterType = this->resolveType( parameter->type );
					methodParameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
					methodParameterNames.push_back( parameter->name );
				}
				TypeSharedPointer methodReturnType = functionMethod.returnType ? this->resolveType( functionMethod.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer methodFunctionType = this->typeRegistry.makeFunction( methodParameterTypes, methodReturnType );
				std::static_pointer_cast<FunctionType>( methodFunctionType )->parameterNames = std::move( methodParameterNames );
				MethodInfo methodInformation;
				methodInformation.name = functionMethod.name;
				methodInformation.type = methodFunctionType;
				methodInformation.access = functionMethod.access;
				methodInformation.isVirtual = functionMethod.isVirtual;
				methodInformation.isOverride = functionMethod.isOverride;
				methodInformation.isStatic = functionMethod.isStatic;
				methodInformation.isFinal = functionMethod.isFinal;
				methodInformation.isProperty = functionMethod.isProperty;
				methodInformation.virtualTableIndex = -1;
				structType->methods.push_back( methodInformation );
			}
		}
		for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : declaration.nestedDeclarations ) {
			this->analyzeDeclaration( nestedDeclaration );
		}
		for( std::unordered_map<std::string, TypeSharedPointer>::iterator savedIterator = savedGenericParams.begin(); savedIterator != savedGenericParams.end(); ++savedIterator ) {
			this->typeRegistry.registerType( savedIterator->first, savedIterator->second );
		}
		this->popScope();
		this->currentGenericParameterNames = savedCurrentGenericParams;
	}
	
	void Analyzer::analyzeTraitDeclaration( ast::nodes::TraitDeclaration& declaration ) {
		this->validateReservedMetadataName( declaration.name, declaration.source );
		TraitTypeSharedPointer traitType = std::dynamic_pointer_cast<TraitType>( lookupTypeForDeclaration( this->typeRegistry, Type::Kind::Trait, declaration.name, declaration.source, &declaration ) );
		if( traitType == nullptr ) {
			return;
		}
		for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
			traitType->genericParameters.push_back( genericParameterType );
		}
		for( ast::nodes::FieldDeclarationSharedPointer& fieldDeclaration : declaration.fields ) {
			this->validateReservedMetadataName( fieldDeclaration->name, fieldDeclaration->source );
			TypeSharedPointer fieldType = this->resolveType( fieldDeclaration->type );
			FieldInfo fieldInformation;
			fieldInformation.name = fieldDeclaration->name;
			fieldInformation.type = fieldType ? fieldType : this->typeRegistry.getError();
			fieldInformation.access = fieldDeclaration->access;
			fieldInformation.index = static_cast<int>( traitType->fields.size() );
			traitType->fields.push_back( fieldInformation );
		}
		for( ast::nodes::DeclarationSharedPointer& methodDeclaration : declaration.methods ) {
			if( methodDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *methodDeclaration );
				std::vector<TypeSharedPointer> parameterTypes;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDeclaration.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterType = this->resolveType( parameter->type );
					parameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
				}
				TypeSharedPointer returnType = functionDeclaration.returnType ? this->resolveType( functionDeclaration.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer functionType = this->typeRegistry.makeFunction( parameterTypes, returnType );
				MethodInfo methodInformation;
				methodInformation.name = functionDeclaration.name;
				methodInformation.type = functionType;
				methodInformation.access = functionDeclaration.access;
				methodInformation.isVirtual = false;
				methodInformation.isOverride = false;
				methodInformation.isStatic = functionDeclaration.isStatic;
				methodInformation.isFinal = false;
				methodInformation.isProperty = functionDeclaration.isProperty;
				methodInformation.virtualTableIndex = -1;
				if( functionDeclaration.isProperty ) {
					this->validatePropertyDeclaration( functionDeclaration );
				}
				traitType->methods.push_back( methodInformation );
			}
		}
	}
	
	void Analyzer::analyzeTypeAliasDeclaration( ast::nodes::TypeAliasDeclaration& declaration ) {
		this->validateReservedMetadataName( declaration.name, declaration.source );
		TypeSharedPointer resolvedType = this->resolveType( declaration.aliasedTypeNode );
		if( resolvedType ) {
			this->typeRegistry.registerType( declaration.name, resolvedType );
		}
	}
	
	TypeSharedPointer Analyzer::analyzeUnaryExpression( ast::nodes::UnaryExpression& expression ) {
		TypeSharedPointer operandType = this->analyzeExpression( expression.operand );
		if( operandType == nullptr ) {
			return this->typeRegistry.getError();
		}
		switch( expression.operation ) {
			case token::Type::Minus: {
				if( operandType->isNumeric() || descriptor::Builtin::numericOopNames.count( operandType->name ) > 0 ) {
					return operandType;
				}
				if( operandType->kind == Type::Kind::Class || operandType->kind == Type::Kind::Struct ) {
					ClassTypeSharedPointer classType = std::dynamic_pointer_cast<ClassType>( operandType );
					if( classType ) {
						if( classType->implementsInterface( qualname::Negatable ) ) {
							return operandType;
						}
						if( classType->findMethod( qualname::interfaces::negatable::methods::Negate ) ) {
							std::string missingInterfaceError = fmt::format( "class \"{}\" has \"negate\" method but does not implement Negatable interface", classType->name );
							this->diagnostic.error( expression.source, missingInterfaceError );
							return operandType;
						}
					}
				}
				std::string cannotNegateErrorMessage = fmt::format( "cannot negate type \"{}\"", operandType->toString() );
				this->diagnostic.error( expression.source, cannotNegateErrorMessage );
				return this->typeRegistry.getError();
			}
			case token::Type::KeywordNot:
			case token::Type::Bang: {
				semantic::TypeSharedPointer boolCheckType = this->typeRegistry.getBool();
				if( operandType->isBool() == false && this->typeRegistry.isAssignable( boolCheckType, operandType ) == false ) {
					this->diagnostic.error( expression.source, "logical not requires boolean operand" );
					return this->typeRegistry.getError();
				}
				return this->typeRegistry.getBool();
			}
			case token::Type::Tilde: {
				if( operandType->isIntegral() == false ) {
					this->diagnostic.error( expression.source, "bitwise not requires integer operand" );
					return this->typeRegistry.getError();
				}
				return operandType;
			}
			case token::Type::KeywordAddressof: {
				return this->typeRegistry.lookupType( qualname::classes::i64::Name );
			}
			case token::Type::Ampersand: {
				return this->typeRegistry.makeReference( operandType );
			}
			case token::Type::Star: {
				if( operandType->kind == Type::Kind::Pointer ) {
					if( this->currentScope->isInsideUnsafe() == false ) {
						this->diagnostic.error( expression.source, "dereferencing raw pointer requires \"unsafe\" block" );
					}
					return std::static_pointer_cast<PointerType>( operandType )->inner;
				}
				if( operandType->kind == Type::Kind::Reference ) {
					return std::static_pointer_cast<ReferenceType>( operandType )->inner;
				}
				std::string cannotDereferenceErrorMessage = fmt::format( "cannot dereference type \"{}\"", operandType->toString() );
				this->diagnostic.error( expression.source, cannotDereferenceErrorMessage );
				return this->typeRegistry.getError();
			}
			case token::Type::Increment:
			case token::Type::Decrement: {
				if( operandType->isNumeric() == false && operandType->isIntegral() == false ) {
					if( descriptor::Builtin::numericOopNames.count( operandType->name ) == 0 ) {
						std::string errorMessage = fmt::format( "increment/decrement requires numeric type, got \"{}\"", operandType->toString() );
						this->diagnostic.error( expression.source, errorMessage );
						return this->typeRegistry.getError();
					}
				}
				return operandType;
			}
			default:
				return operandType;
		}
	}
	
	void Analyzer::analyzeUnsafeBlockStatement( ast::nodes::UnsafeBlockStatement& statement ) {
		this->pushScope( Scope::Kind::Unsafe );
		for( ast::nodes::StatementSharedPointer& blockStatement : statement.body ) {
			this->analyzeStatement( blockStatement );
		}
		this->popScope();
	}
	
	void Analyzer::analyzeVariableStatement( ast::nodes::VariableStatement& statement ) {
		TypeSharedPointer variableType;
		if( statement.type ) {
			variableType = this->resolveType( statement.type );
		}
		if( statement.initializer ) {
			TypeSharedPointer savedExpectedTypeHint = this->expectedTypeHint;
			if( variableType != nullptr ) {
				this->expectedTypeHint = variableType;
			}
			TypeSharedPointer initializerType = this->analyzeExpression( statement.initializer );
			this->expectedTypeHint = savedExpectedTypeHint;
			if( variableType && variableType->kind == Type::Kind::Meta && initializerType && initializerType->kind != Type::Kind::Meta ) {
				initializerType = this->typeRegistry.makeMeta( initializerType );
			}
			if( variableType == nullptr ) {
				variableType = initializerType;
			}
			else if( initializerType &&
				this->isExpectedTypeCompatibleWithArgument( variableType, statement.initializer, initializerType ) == false ) {
				bool autoWrapped = false;
				if( variableType->kind == Type::Kind::Class &&
					statement.initializer->kind != ast::Node::Kind::TupleExpression ) {
					ClassTypeSharedPointer declaredClassType = std::static_pointer_cast<ClassType>( variableType );
					if( declaredClassType->name.rfind( qualname::classes::tuple::Name, 0 ) == 0 ||
						declaredClassType->qualified.rfind( qualname::classes::tuple::Qualified, 0 ) == 0 ) {
						std::vector<ast::nodes::ExpressionSharedPointer> tupleElements;
						tupleElements.push_back( statement.initializer );
						statement.initializer = std::make_shared<ast::nodes::TupleExpression>(
							std::move( tupleElements ), statement.initializer->source
						);
						initializerType = this->analyzeExpression( statement.initializer );
						autoWrapped = true;
					}
				}
				if( autoWrapped == false ||
					( initializerType && this->typeRegistry.isAssignable( variableType, initializerType ) == false ) ) {
					std::string typeMismatchErrorMessage = fmt::format( "cannot assign value of type \"{}\" to variable of type \"{}\"", initializerType->toString(), variableType->toString() );
					this->diagnostic.error( statement.source, typeMismatchErrorMessage );
				}
			}
			if( variableType != nullptr && this->isRejectedCallableConversion( variableType, statement.initializer, initializerType ) ) {
				std::string callableInitErrorMessage = fmt::format( "cannot assign runtime function value of type \"{}\" to Callable \"{}\": only compile-time function symbols, lambdas, and method references can convert to Callable", initializerType->toString(), variableType->toString() );
				this->diagnostic.error( statement.source, callableInitErrorMessage );
			}
		}
		if( variableType == nullptr ) {
			variableType = this->typeRegistry.getError();
		}
		lookup::SourceSharedPointer variableSource = statement.nameSource ? statement.nameSource : statement.source;
		SymbolSharedPointer variableSymbol = std::make_shared<Symbol>( statement.name, Symbol::Kind::Variable, variableSource, variableType );
		variableSymbol->isMutable = statement.isMutable;
		variableSymbol->isInitialized = statement.initializer != nullptr || ( variableType && variableType->kind == Type::Kind::Optional );
		if( this->currentScope->define( statement.name, variableSymbol ) == false ) {
			std::string redefinitionErrorMessage = fmt::format( "redefinition of variable \"{}\"", statement.name );
			this->diagnostic.error( variableSource, redefinitionErrorMessage );
		}
	}
	
	void Analyzer::analyzeWhileStatement( ast::nodes::WhileStatement& statement ) {
		TypeSharedPointer conditionType = this->analyzeExpression( statement.condition );
		if( conditionType && conditionType->isBool() == false && conditionType->kind != Type::Kind::Optional && conditionType->isError() == false ) {
			this->diagnostic.error( statement.condition->source, "condition must be of type \"bool\"" );
		}
		this->pushScope( Scope::Kind::Loop );
		for( ast::nodes::StatementSharedPointer& bodyStatement : statement.body ) {
			this->analyzeStatement( bodyStatement );
		}
		this->popScope();
	}
	
	void Analyzer::buildVTable( ClassTypeSharedPointer classType ) {
		if( classType->baseClass && classType->baseClass->kind == Type::Kind::Class ) {
			ClassTypeSharedPointer baseClass = std::static_pointer_cast<ClassType>( classType->baseClass );
			classType->virtualTable = baseClass->virtualTable;
		}
		for( MethodInfo& methodInformation : classType->methods ) {
			if( methodInformation.isVirtual == false && methodInformation.isOverride == false ) {
				continue;
			}
			bool methodFoundInVTable = false;
			for( size_t vtableIndex = 0; vtableIndex < classType->virtualTable.size(); vtableIndex++ ) {
				if( classType->virtualTable[vtableIndex]->name == methodInformation.name ) {
					classType->virtualTable[vtableIndex] = &methodInformation;
					methodInformation.virtualTableIndex = static_cast<int>( vtableIndex );
					methodFoundInVTable = true;
					break;
				}
			}
			if( methodFoundInVTable == false ) {
				methodInformation.virtualTableIndex = static_cast<int>( classType->virtualTable.size() );
				classType->virtualTable.push_back( &methodInformation );
			}
		}
	}
	
	std::string Analyzer::buildSnippetForFunction( const FunctionTypeSharedPointer& funcType ) {
		std::string snippet = "(";
		int tabStop = 1;
		for( size_t i = 0; i < funcType->parameterTypes.size(); i++ ) {
			if( i > 0 ) {
				snippet+= ", ";
			}
			std::string paramName;
			if( i < funcType->parameterNames.size() && funcType->parameterNames[i].empty() == false ) {
				paramName = funcType->parameterNames[i];
			}
			else {
				paramName = funcType->parameterTypes[i]->toString();
			}
			snippet+= fmt::format( "${{{}:{}}}", tabStop, paramName );
			tabStop++;
		}
		snippet+= ")$0";
		return snippet;
	}
	
	void Analyzer::collectScopeCompletions( const std::string& prefix, const lookup::SourceSharedPointer& triggerSource ) {
		std::unordered_set<std::string> seenLabels;
		int depth = 0;
		ScopeSharedPointer scope = this->currentScope;
		while( scope ) {
			int priority;
			if( depth == 0 ) {
				priority = 0;
			}
			else if( scope->kind() == Scope::Kind::Global ) {
				priority = 2;
			}
			else {
				priority = 1;
			}
			for( const std::pair<const std::string, std::vector<SymbolSharedPointer>>& symbolEntry : scope->symbols() ) {
				const std::string& symbolName = symbolEntry.first;
				if( seenLabels.count( symbolName ) > 0 ) continue;
				if( symbolEntry.second.empty() ) continue;
				seenLabels.insert( symbolName );
				const SymbolSharedPointer& symbol = symbolEntry.second.front();
				std::string typeString = symbol->typeref ? symbol->typeref->toString() : "";
				CompletionItem item( symbolName, symbol->kind, typeString );
				item.sortPriority = priority;
				if( triggerSource != nullptr && triggerSource->location != nullptr ) {
					item.editRangeLine = triggerSource->location->line;
					item.editRangeStartColumn = triggerSource->location->column;
					item.editRangeEndColumn = triggerSource->location->column + static_cast<uint32_t>( prefix.size() );
				}
				if( symbol->kind == Symbol::Kind::Function && symbol->typeref != nullptr
					&& symbol->typeref->kind == Type::Kind::Function ) {
					FunctionTypeSharedPointer funcType = std::static_pointer_cast<FunctionType>( symbol->typeref );
					item.insertText = symbolName + this->buildSnippetForFunction( funcType );
					item.insertTextFormat = 2;
				}
				this->completionItems.push_back( std::move( item ) );
			}
			scope = scope->parent();
			depth++;
		}
		for( const std::string& typeName : this->typeRegistry.typeNames() ) {
			if( seenLabels.count( typeName ) > 0 ) continue;
			seenLabels.insert( typeName );
			CompletionItem item( typeName, Symbol::Kind::Type );
			item.sortPriority = 3;
			if( triggerSource != nullptr && triggerSource->location != nullptr ) {
				item.editRangeLine = triggerSource->location->line;
				item.editRangeStartColumn = triggerSource->location->column;
				item.editRangeEndColumn = triggerSource->location->column + static_cast<uint32_t>( prefix.size() );
			}
			this->completionItems.push_back( std::move( item ) );
		}
	}
	
	void Analyzer::collectTypeCompletions( TypeSharedPointer type, const lookup::SourceSharedPointer& triggerSource ) {
		if( type == nullptr ) return;
		bool isInsideTargetClass = this->currentScope->isInsideClass()
			&& this->currentScope->classType != nullptr;
		std::unordered_set<std::string> seenLabels;
		std::function<void( const MethodInfo& )> addMethodItem = [&]( const MethodInfo& method ) {
			if( seenLabels.count( method.name ) > 0 ) return;
			if( method.access == ast::AccessModifier::Private && isInsideTargetClass == false ) return;
			if( method.access == ast::AccessModifier::Protect && isInsideTargetClass == false ) return;
			seenLabels.insert( method.name );
			CompletionItem item( method.name, Symbol::Kind::Function, method.type ? method.type->toString() : "" );
			item.sortPriority = 0;
			if( method.isProperty == false && method.type != nullptr
				&& method.type->kind == Type::Kind::Function ) {
				FunctionTypeSharedPointer funcType = std::static_pointer_cast<FunctionType>( method.type );
				item.insertText = method.name + this->buildSnippetForFunction( funcType );
				item.insertTextFormat = 2;
			}
			if( triggerSource != nullptr && triggerSource->location != nullptr ) {
				item.editRangeLine = triggerSource->location->line;
				item.editRangeStartColumn = triggerSource->location->column;
				item.editRangeEndColumn = triggerSource->location->column;
			}
			this->completionItems.push_back( std::move( item ) );
		};
		std::function<void( const FieldInfo& )> addFieldItem = [&]( const FieldInfo& field ) {
			if( seenLabels.count( field.name ) > 0 ) return;
			if( field.access == ast::AccessModifier::Private && isInsideTargetClass == false ) return;
			if( field.access == ast::AccessModifier::Protect && isInsideTargetClass == false ) return;
			seenLabels.insert( field.name );
			CompletionItem item( field.name, Symbol::Kind::Field, field.type ? field.type->toString() : "" );
			item.sortPriority = 0;
			if( triggerSource != nullptr && triggerSource->location != nullptr ) {
				item.editRangeLine = triggerSource->location->line;
				item.editRangeStartColumn = triggerSource->location->column;
				item.editRangeEndColumn = triggerSource->location->column;
			}
			this->completionItems.push_back( std::move( item ) );
		};
		if( type->kind == Type::Kind::Class ) {
			ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( type );
			for( const FieldInfo& field : classType->fields ) {
				addFieldItem( field );
			}
			for( const MethodInfo& method : classType->methods ) {
				addMethodItem( method );
			}
			if( classType->baseClass ) {
				this->collectTypeCompletions( classType->baseClass, triggerSource );
			}
		}
		else if( type->kind == Type::Kind::Struct ) {
			StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( type );
			for( const FieldInfo& field : structType->fields ) {
				addFieldItem( field );
			}
			for( const MethodInfo& method : structType->methods ) {
				addMethodItem( method );
			}
		}
		else if( type->kind == Type::Kind::Interface ) {
			InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( type );
			for( const MethodInfo& method : interfaceType->methods ) {
				addMethodItem( method );
			}
			for( const TypeSharedPointer& parentInterface : interfaceType->parentInterfaces ) {
				this->collectTypeCompletions( parentInterface, triggerSource );
			}
		}
		else if( type->kind == Type::Kind::Enum ) {
			EnumTypeSharedPointer enumType = std::static_pointer_cast<EnumType>( type );
			for( const EnumVariantInfo& variant : enumType->variants ) {
				if( seenLabels.count( variant.name ) > 0 ) continue;
				seenLabels.insert( variant.name );
				CompletionItem item( variant.name, Symbol::Kind::EnumVariant );
				item.sortPriority = 0;
				if( triggerSource != nullptr && triggerSource->location != nullptr ) {
					item.editRangeLine = triggerSource->location->line;
					item.editRangeStartColumn = triggerSource->location->column;
					item.editRangeEndColumn = triggerSource->location->column;
				}
				this->completionItems.push_back( std::move( item ) );
			}
			for( const MethodInfo& method : enumType->methods ) {
				addMethodItem( method );
			}
		}
	}
	
	void Analyzer::computeMemoryLayout( ClassTypeSharedPointer classType ) {
		int currentMemoryOffset = 0;
		if( classType->virtualTable.empty() == false ) {
			currentMemoryOffset = 8; 
		}
		for( FieldInfo& field : classType->fields ) {
			int fieldSize = 8; 
			int fieldAlignmentRequirement = 8;
			if( field.type ) {
				if( field.type->kind == Type::Kind::Integer ) {
					IntegerTypeSharedPointer integerType = std::static_pointer_cast<IntegerType>( field.type );
					fieldSize = integerType->bitWidth / 8;
					fieldAlignmentRequirement = fieldSize;
				}
				else if( field.type->kind == Type::Kind::Float ) {
					FloatTypeSharedPointer floatType = std::static_pointer_cast<FloatType>( field.type );
					fieldSize = floatType->bitWidth / 8;
					fieldAlignmentRequirement = fieldSize;
				}
				else if( field.type->kind == Type::Kind::Bool ) {
					fieldSize = 1;
					fieldAlignmentRequirement = 1;
				}
				else if( field.type->kind == Type::Kind::Char ) {
					fieldSize = 4;
					fieldAlignmentRequirement = 4;
				}
			}
			currentMemoryOffset = ( currentMemoryOffset + fieldAlignmentRequirement - 1 ) & ~( fieldAlignmentRequirement - 1 );
			currentMemoryOffset+= fieldSize;
		}
		classType->objectSize = ( currentMemoryOffset + classType->alignment - 1 ) & ~( classType->alignment - 1 );
	}
	
	void Analyzer::popScope() {
		if( this->currentScope->parent() ) {
			this->currentScope = this->currentScope->parent();
		}
	}

	Analyzer::ScopeGuard::ScopeGuard( Analyzer& analyzer, Scope::Kind kind ) : analyzer_( analyzer ) {
		this->analyzer_.pushScope( kind );
	}

	Analyzer::ScopeGuard::~ScopeGuard() {
		this->analyzer_.popScope();
	}

	void Analyzer::populateClassMembers( ClassTypeSharedPointer classType ) {
		if( classType == nullptr || classType->astDeclaration == nullptr ) {
			return;
		}
		if( classType->fields.empty() == false ) {
			return;
		}
		ScopeGuard classScopeGuard( *this, Scope::Kind::Class );
		this->currentScope->classType = classType;
		ast::nodes::ClassDeclaration* classAst = classType->astDeclaration;
		if( classType->genericParameters.empty() ) {
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : classAst->genericParameters ) {
				classType->genericParameters.push_back( std::make_shared<GenericParameterType>( genericParameter->name ) );
			}
		}
		std::unordered_map<std::string, TypeSharedPointer> savedGenericParams;
		for( TypeSharedPointer& parameter : classType->genericParameters ) {
			TypeSharedPointer existing = this->typeRegistry.lookupType( parameter->name );
			if( existing != nullptr ) {
				savedGenericParams[parameter->name] = existing;
			}
			this->typeRegistry.registerType( parameter->name, parameter );
		}
		if( classAst->baseClassType ) {
			TypeSharedPointer resolvedBaseType = this->resolveType( classAst->baseClassType );
			if( resolvedBaseType && resolvedBaseType->kind == Type::Kind::Class ) {
				classType->baseClass = resolvedBaseType;
			}
		}
		for( ast::nodes::TypeNodeSharedPointer& interfaceNode : classAst->interfaces ) {
			TypeSharedPointer interfaceType = this->resolveType( interfaceNode );
			if( interfaceType && interfaceType->kind == Type::Kind::Interface ) {
				classType->interfaces.push_back( interfaceType );
			}
		}
		int currentFieldIndex = 0;
		if( classType->baseClass && classType->baseClass->kind == Type::Kind::Class ) {
			std::vector<ClassTypeSharedPointer> ancestors;
			ClassTypeSharedPointer baseTracker = std::static_pointer_cast<ClassType>( classType->baseClass );
			while( baseTracker ) {
				if( baseTracker->fields.empty() && baseTracker->astDeclaration ) {
					this->populateClassMembers( baseTracker );
				}
				ancestors.push_back( baseTracker );
				if( baseTracker->baseClass && baseTracker->baseClass->kind == Type::Kind::Class ) {
					baseTracker = std::static_pointer_cast<ClassType>( baseTracker->baseClass );
				}
				else {
					break;
				}
			}
			std::unordered_set<std::string> addedFields;
			for( std::vector<ClassTypeSharedPointer>::reverse_iterator ancestorIterator = ancestors.rbegin(); ancestorIterator != ancestors.rend(); ++ancestorIterator ) {
				for( FieldInfo& inheritedField : ( *ancestorIterator )->fields ) {
					if( addedFields.insert( inheritedField.name ).second ) {
						FieldInfo copiedField = inheritedField;
						copiedField.index = currentFieldIndex++;
						classType->fields.push_back( copiedField );
					}
				}
			}
		}
		for( ast::nodes::FieldDeclarationSharedPointer& fieldDeclaration : classAst->fields ) {
			TypeSharedPointer fieldType = this->resolveType( fieldDeclaration->type );
			FieldInfo fieldInformation;
			fieldInformation.name = fieldDeclaration->name;
			fieldInformation.type = fieldType ? fieldType : this->typeRegistry.getError();
			fieldInformation.access = fieldDeclaration->access;
			fieldInformation.isStatic = fieldDeclaration->isStatic;
			fieldInformation.isInitialized = classAst->isBuiltin || fieldDeclaration->defaultValue != nullptr || ( fieldInformation.type && fieldInformation.type->kind == Type::Kind::Optional );
			fieldInformation.index = currentFieldIndex++;
			classType->fields.push_back( fieldInformation );
		}
		for( ast::nodes::DeclarationSharedPointer& methodNode : classAst->methods ) {
			if( methodNode == nullptr || methodNode->kind != ast::Node::Kind::FunctionDeclaration ) {
				continue;
			}
			ast::nodes::FunctionDeclaration& functionDecl = static_cast<ast::nodes::FunctionDeclaration&>( *methodNode );
			std::vector<TypeSharedPointer> methodParameterTypes;
			std::vector<std::string> methodParamNames;
			size_t methodRequiredParamCount = 0;
			for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDecl.parameters ) {
				if( parameter->isSelf ) {
					continue;
				}
				TypeSharedPointer parameterType = this->resolveType( parameter->type );
				methodParameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
				methodParamNames.push_back( parameter->name );
				if( parameter->defaultValue == nullptr && parameter->isVariadic == false && parameter->isKeyword == false ) {
					methodRequiredParamCount++;
				}
			}
			TypeSharedPointer returnType = functionDecl.returnType ? this->resolveType( functionDecl.returnType ) : this->typeRegistry.getVoid();
			TypeSharedPointer methodFuncType = this->typeRegistry.makeFunction( methodParameterTypes, returnType );
			FunctionTypeSharedPointer methodFuncTypeCast = std::static_pointer_cast<FunctionType>( methodFuncType );
			methodFuncTypeCast->parameterNames = std::move( methodParamNames );
			methodFuncTypeCast->requiredParameterCount = methodRequiredParamCount;
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : functionDecl.genericParameters ) {
				methodFuncTypeCast->genericParameterNames.push_back( genericParameter->name );
			}
			MethodInfo methodInformation;
			methodInformation.name = functionDecl.name;
			methodInformation.type = methodFuncType;
			methodInformation.access = functionDecl.access;
			methodInformation.isVirtual = functionDecl.isVirtual || functionDecl.isAbstract;
			methodInformation.isOverride = functionDecl.isOverride;
			methodInformation.isStatic = functionDecl.isStatic;
			methodInformation.isFinal = functionDecl.isFinal;
			methodInformation.isNative = functionDecl.isNative;
			methodInformation.isProperty = functionDecl.isProperty;
			methodInformation.virtualTableIndex = -1;
			if( functionDecl.isNative && qualname::isOopWrapper( classType->qualified ) &&
				lookupCompilerIntrinsic( classType->name, functionDecl.name ) == nullptr ) {
				std::string missingIntrinsicErrorMessage = fmt::format(
					"native method \"{}\" in class \"{}\" has no registered compiler intrinsic",
					functionDecl.name,
					classType->name
				);
				this->diagnostic.error( functionDecl.source, missingIntrinsicErrorMessage );
			}
			classType->methods.push_back( methodInformation );
		}
		for( std::unordered_map<std::string, TypeSharedPointer>::iterator savedIterator = savedGenericParams.begin(); savedIterator != savedGenericParams.end(); ++savedIterator ) {
			this->typeRegistry.registerType( savedIterator->first, savedIterator->second );
		}
	}

	void Analyzer::populateInterfaceMethods( InterfaceTypeSharedPointer interfaceType ) {
		if( interfaceType == nullptr || interfaceType->astDeclaration == nullptr ) {
			return;
		}
		if( interfaceType->inheritanceResolved || interfaceType->methodsPopulating ) {
			return;
		}
		interfaceType->methodsPopulating = true;
		ast::nodes::InterfaceDeclaration* interfaceAst = interfaceType->astDeclaration;
		if( interfaceType->genericParameters.empty() ) {
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : interfaceAst->genericParameters ) {
				interfaceType->genericParameters.push_back( std::make_shared<GenericParameterType>( genericParameter->name ) );
			}
		}
		std::unordered_map<std::string, TypeSharedPointer> savedGenericParams;
		for( TypeSharedPointer& parameter : interfaceType->genericParameters ) {
			TypeSharedPointer existing = this->typeRegistry.lookupType( parameter->name );
			if( existing != nullptr ) {
				savedGenericParams[parameter->name] = existing;
			}
			this->typeRegistry.registerType( parameter->name, parameter );
		}
		if( interfaceType->parentInterfaces.empty() ) {
			for( ast::nodes::TypeNodeSharedPointer& parentNode : interfaceAst->parentInterfaces ) {
				TypeSharedPointer parentType = this->resolveType( parentNode );
				if( parentType && parentType->kind == Type::Kind::Interface ) {
					interfaceType->parentInterfaces.push_back( parentType );
				}
			}
		}
		if( interfaceType->methods.empty() ) {
			for( ast::nodes::DeclarationSharedPointer& methodNode : interfaceAst->methods ) {
				if( methodNode->kind != ast::Node::Kind::FunctionDeclaration ) {
					continue;
				}
				ast::nodes::FunctionDeclaration& functionDecl = static_cast<ast::nodes::FunctionDeclaration&>( *methodNode );
				for( TypeSharedPointer& parameter : interfaceType->genericParameters ) {
					this->typeRegistry.registerType( parameter->name, parameter );
				}
				std::vector<TypeSharedPointer> methodParameterTypes;
				std::vector<std::string> methodParamNames;
				for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDecl.parameters ) {
					if( parameter->isSelf ) {
						continue;
					}
					TypeSharedPointer parameterType = this->resolveType( parameter->type );
					methodParameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
					methodParamNames.push_back( parameter->name );
				}
				TypeSharedPointer returnType = functionDecl.returnType ? this->resolveType( functionDecl.returnType ) : this->typeRegistry.getVoid();
				TypeSharedPointer methodFuncType = this->typeRegistry.makeFunction( methodParameterTypes, returnType );
				std::static_pointer_cast<FunctionType>( methodFuncType )->parameterNames = std::move( methodParamNames );
				MethodInfo methodInformation;
				methodInformation.name = functionDecl.name;
				methodInformation.type = methodFuncType;
				methodInformation.access = functionDecl.access;
				methodInformation.isVirtual = true;
				methodInformation.isProperty = functionDecl.isProperty;
				methodInformation.isStatic = functionDecl.isStatic;
				methodInformation.virtualTableIndex = -1;
				interfaceType->methods.push_back( methodInformation );
			}
		}
		for( TypeSharedPointer& parentInterface : interfaceType->parentInterfaces ) {
			if( parentInterface && parentInterface->kind == Type::Kind::Interface ) {
				InterfaceTypeSharedPointer parentInterfacePtr = std::static_pointer_cast<InterfaceType>( parentInterface );
				this->populateInterfaceMethods( parentInterfacePtr );
				for( MethodInfo& parentMethod : parentInterfacePtr->methods ) {
					bool isDuplicate = false;
					for( MethodInfo& existingMethod : interfaceType->methods ) {
						if( existingMethod.name == parentMethod.name ) {
							isDuplicate = true;
							break;
						}
					}
					if( isDuplicate == false ) {
						interfaceType->methods.push_back( parentMethod );
					}
				}
			}
		}
		for( std::unordered_map<std::string, TypeSharedPointer>::iterator savedIterator = savedGenericParams.begin(); savedIterator != savedGenericParams.end(); ++savedIterator ) {
			this->typeRegistry.registerType( savedIterator->first, savedIterator->second );
		}
		{
			std::vector<std::string> orderedNames;
			std::set<std::string> addedNames;
			for( const TypeSharedPointer& parentType : interfaceType->parentInterfaces ) {
				if( parentType == nullptr || parentType->kind != Type::Kind::Interface ) {
					continue;
				}
				InterfaceType* parentInterface = static_cast<InterfaceType*>( parentType.get() );
				for( const std::string& methodName : parentInterface->methodOrder ) {
					if( addedNames.count( methodName ) == 0 ) {
						orderedNames.push_back( methodName );
						addedNames.insert( methodName );
					}
				}
			}
			for( const MethodInfo& method : interfaceType->methods ) {
				if( addedNames.count( method.name ) == 0 ) {
					orderedNames.push_back( method.name );
					addedNames.insert( method.name );
				}
			}
			std::vector<MethodInfo> reorderedMethods;
			for( const std::string& name : orderedNames ) {
				for( const MethodInfo& existingMethod : interfaceType->methods ) {
					if( existingMethod.name == name ) {
						reorderedMethods.push_back( existingMethod );
						break;
					}
				}
			}
			interfaceType->methods = reorderedMethods;
		}
		interfaceType->methodOrder.clear();
		for( int methodIndex = 0; methodIndex < static_cast<int>( interfaceType->methods.size() ); methodIndex++ ) {
			interfaceType->methods[methodIndex].interfaceTableIndex = methodIndex;
			interfaceType->methodOrder.push_back( interfaceType->methods[methodIndex].name );
		}
		interfaceType->inheritanceResolved = true;
		interfaceType->methodsPopulating = false;
	}
	
	void Analyzer::populateStructFields( StructTypeSharedPointer structType ) {
		if( structType == nullptr || structType->astDeclaration == nullptr ) {
			return;
		}
		if( structType->fields.empty() == false ) {
			return;
		}
		ScopeGuard structScopeGuard( *this, Scope::Kind::Class );
		this->currentScope->classType = structType;
		ast::nodes::StructDeclaration* structAst = structType->astDeclaration;
		if( structType->genericParameters.empty() ) {
			for( ast::nodes::GenericParameterSharedPointer& genericParameter : structAst->genericParameters ) {
				structType->genericParameters.push_back( std::make_shared<GenericParameterType>( genericParameter->name ) );
			}
		}
		std::unordered_map<std::string, TypeSharedPointer> savedGenericParams;
		for( TypeSharedPointer& parameter : structType->genericParameters ) {
			TypeSharedPointer existing = this->typeRegistry.lookupType( parameter->name );
			if( existing != nullptr ) {
				savedGenericParams[parameter->name] = existing;
			}
			this->typeRegistry.registerType( parameter->name, parameter );
		}
		int currentFieldIndex = 0;
		for( ast::nodes::FieldDeclarationSharedPointer& fieldDeclaration : structAst->fields ) {
			TypeSharedPointer fieldType = this->resolveType( fieldDeclaration->type );
			FieldInfo fieldInformation;
			fieldInformation.name = fieldDeclaration->name;
			fieldInformation.type = fieldType ? fieldType : this->typeRegistry.getError();
			fieldInformation.access = fieldDeclaration->access;
			fieldInformation.index = currentFieldIndex++;
			structType->fields.push_back( fieldInformation );
		}
		for( ast::nodes::DeclarationSharedPointer& methodNode : structAst->methods ) {
			if( methodNode == nullptr || methodNode->kind != ast::Node::Kind::FunctionDeclaration ) {
				continue;
			}
			ast::nodes::FunctionDeclaration& functionDecl = static_cast<ast::nodes::FunctionDeclaration&>( *methodNode );
			std::vector<TypeSharedPointer> methodParameterTypes;
			std::vector<std::string> methodParamNames;
			for( ast::nodes::FunctionParameterSharedPointer& parameter : functionDecl.parameters ) {
				if( parameter->isSelf ) {
					continue;
				}
				TypeSharedPointer parameterType = this->resolveType( parameter->type );
				methodParameterTypes.push_back( parameterType ? parameterType : this->typeRegistry.getError() );
				methodParamNames.push_back( parameter->name );
			}
			TypeSharedPointer returnType = functionDecl.returnType ? this->resolveType( functionDecl.returnType ) : this->typeRegistry.getVoid();
			TypeSharedPointer methodFuncType = this->typeRegistry.makeFunction( methodParameterTypes, returnType );
			std::static_pointer_cast<FunctionType>( methodFuncType )->parameterNames = std::move( methodParamNames );
			MethodInfo methodInformation;
			methodInformation.name = functionDecl.name;
			methodInformation.type = methodFuncType;
			methodInformation.access = functionDecl.access;
			methodInformation.isStatic = functionDecl.isStatic;
			methodInformation.isProperty = functionDecl.isProperty;
			methodInformation.virtualTableIndex = -1;
			structType->methods.push_back( methodInformation );
		}
		for( std::unordered_map<std::string, TypeSharedPointer>::iterator savedIterator = savedGenericParams.begin(); savedIterator != savedGenericParams.end(); ++savedIterator ) {
			this->typeRegistry.registerType( savedIterator->first, savedIterator->second );
		}
	}

	void Analyzer::pushScope( Scope::Kind scopeKind ) {
		this->currentScope = std::make_shared<Scope>( scopeKind, this->currentScope );
	}
	
	void Analyzer::registerDeclaredTypeNames(
		const TypeSharedPointer& type,
		const std::string& shortName,
		const std::string& thisQualified,
		const std::string& parentQualified
	) {
		if( type == nullptr ) {
			return;
		}
		this->registeredTypeShortNames_.insert( shortName );
		if( thisQualified.empty() == false ) {
			if( type->package.empty() ) {
				type->package = this->currentPackageName;
				type->qualified = thisQualified;
			}
			else if( this->currentPackageName.empty() == false && type->package == this->currentPackageName ) {
				type->qualified = thisQualified;
			}
		}
		if( parentQualified.empty() ) {
			this->typeRegistry.registerType( shortName, type );
		}
		else if( thisQualified.empty() == false ) {
			this->typeRegistry.registerType( thisQualified, type );
		}
		if( parentQualified.empty() == false && parentQualified != this->currentPackageName ) {
			std::string relativeParentName = parentQualified;
			if( this->currentPackageName.empty() == false ) {
				std::string packagePrefix = this->currentPackageName + ".";
				if( relativeParentName.rfind( packagePrefix, 0 ) == 0 ) {
					relativeParentName = relativeParentName.substr( packagePrefix.size() );
				}
			}
			std::string nestedRelativeName = fmt::format( "{}.{}", relativeParentName, shortName );
			if( nestedRelativeName.empty() == false && nestedRelativeName != shortName && nestedRelativeName != thisQualified ) {
				TypeSharedPointer existingRelativeType = this->typeRegistry.lookupType( nestedRelativeName );
				if( existingRelativeType == nullptr || existingRelativeType->qualified == type->qualified ) {
					this->typeRegistry.registerType( nestedRelativeName, type );
				}
			}
		}
	}
	
	void Analyzer::registerTypeDeclaration( ast::nodes::DeclarationSharedPointer& declaration, const std::string& parentQualified ) {
		if( declaration == nullptr ) {
			return;
		}
		std::function<std::string( const std::string& )> buildQualified = [&]( const std::string& typeName ) -> std::string {
			if( parentQualified.empty() == false ) {
				return fmt::format( "{}.{}", parentQualified, typeName );
			}
			if( this->currentPackageName.empty() == false ) {
				return fmt::format( "{}.{}", this->currentPackageName, typeName );
			}
			return typeName;
		};
		switch( declaration->kind ) {
			case ast::Node::Kind::ClassDeclaration: {
				ast::nodes::ClassDeclaration& classDeclaration = static_cast<ast::nodes::ClassDeclaration&>( *declaration );
				std::string thisQualified = buildQualified( classDeclaration.name );
				std::vector<TypeSharedPointer> declaredClassMatches = collectTypesForDeclaration( this->typeRegistry, Type::Kind::Class, classDeclaration.name, classDeclaration.source, &classDeclaration, thisQualified, this->currentPackageName );
				TypeSharedPointer existing = declaredClassMatches.empty() ? nullptr : declaredClassMatches.front();
				if( existing != nullptr && existing->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer existingClass = std::static_pointer_cast<ClassType>( existing );
					if( existingClass->astDeclaration != nullptr ) {
						existingClass->astDeclaration = &classDeclaration;
						existingClass->isAbstract = classDeclaration.isAbstract;
						existingClass->isFinal = classDeclaration.isFinal;
						existingClass->isReadonly = classDeclaration.isReadonly;
						if( existingClass->package.empty() ) {
							existingClass->package = this->currentPackageName;
						}
						if( existingClass->qualified.empty() ) {
							existingClass->qualified = thisQualified;
						}
						this->registerDeclaredTypeNames( existing, classDeclaration.name, thisQualified, parentQualified );
						for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : classDeclaration.nestedDeclarations ) {
							this->registerTypeDeclaration( nestedDeclaration, thisQualified );
						}
						break;
					}
				}
				ClassTypeSharedPointer classType;
				TypeSharedPointer syntheticClass = findAdoptableSyntheticType( this->typeRegistry, Type::Kind::Class, classDeclaration.name, thisQualified, this->currentPackageName );
				if( syntheticClass != nullptr && syntheticClass->kind == Type::Kind::Class ) {
					classType = std::static_pointer_cast<ClassType>( syntheticClass );
				}
				else {
					classType = std::make_shared<ClassType>( classDeclaration.name );
				}
				classType->astDeclaration = &classDeclaration;
				classType->isAbstract = classDeclaration.isAbstract;
				classType->isFinal = classDeclaration.isFinal;
				classType->isReadonly = classDeclaration.isReadonly;
				if( classType->package.empty() ) {
					classType->package = this->currentPackageName;
				}
				if( classType->qualified.empty() ) {
					classType->qualified = thisQualified;
				}
				if( classType->genericParameters.empty() ) {
					for( ast::nodes::GenericParameterSharedPointer& genericParameter : classDeclaration.genericParameters ) {
						classType->genericParameters.push_back( std::make_shared<GenericParameterType>( genericParameter->name ) );
					}
				}
				this->registerDeclaredTypeNames( classType, classDeclaration.name, thisQualified, parentQualified );
				for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : classDeclaration.nestedDeclarations ) {
					this->registerTypeDeclaration( nestedDeclaration, thisQualified );
				}
				break;
			}
			case ast::Node::Kind::StructDeclaration: {
				ast::nodes::StructDeclaration& structDeclaration = static_cast<ast::nodes::StructDeclaration&>( *declaration );
				std::string thisQualified = buildQualified( structDeclaration.name );
				std::vector<TypeSharedPointer> declaredStructMatches = collectTypesForDeclaration( this->typeRegistry, Type::Kind::Struct, structDeclaration.name, structDeclaration.source, &structDeclaration, thisQualified, this->currentPackageName );
				TypeSharedPointer existingStruct = declaredStructMatches.empty() ? nullptr : declaredStructMatches.front();
				if( existingStruct != nullptr && existingStruct->kind == Type::Kind::Struct ) {
					StructTypeSharedPointer existingStructType = std::static_pointer_cast<StructType>( existingStruct );
					if( existingStructType->astDeclaration != nullptr ) {
						existingStructType->astDeclaration = &structDeclaration;
						if( existingStructType->package.empty() ) {
							existingStructType->package = this->currentPackageName;
						}
						if( existingStructType->qualified.empty() ) {
							existingStructType->qualified = thisQualified;
						}
						this->registerDeclaredTypeNames( existingStruct, structDeclaration.name, thisQualified, parentQualified );
						for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : structDeclaration.nestedDeclarations ) {
							this->registerTypeDeclaration( nestedDeclaration, thisQualified );
						}
						break;
					}
				}
				StructTypeSharedPointer structType;
				TypeSharedPointer syntheticStruct = findAdoptableSyntheticType( this->typeRegistry, Type::Kind::Struct, structDeclaration.name, thisQualified, this->currentPackageName );
				if( syntheticStruct != nullptr && syntheticStruct->kind == Type::Kind::Struct ) {
					structType = std::static_pointer_cast<StructType>( syntheticStruct );
				}
				else {
					structType = std::make_shared<StructType>( structDeclaration.name );
				}
				structType->astDeclaration = &structDeclaration;
				if( structType->package.empty() ) {
					structType->package = this->currentPackageName;
				}
				if( structType->qualified.empty() ) {
					structType->qualified = thisQualified;
				}
				if( structType->genericParameters.empty() ) {
					for( ast::nodes::GenericParameterSharedPointer& genericParameter : structDeclaration.genericParameters ) {
						structType->genericParameters.push_back( std::make_shared<GenericParameterType>( genericParameter->name ) );
					}
				}
				this->registerDeclaredTypeNames( structType, structDeclaration.name, thisQualified, parentQualified );
				for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : structDeclaration.nestedDeclarations ) {
					this->registerTypeDeclaration( nestedDeclaration, thisQualified );
				}
				break;
			}
			case ast::Node::Kind::EnumDeclaration: {
				ast::nodes::EnumDeclaration& enumDeclaration = static_cast<ast::nodes::EnumDeclaration&>( *declaration );
				std::string thisQualified = buildQualified( enumDeclaration.name );
				std::vector<TypeSharedPointer> declaredEnumMatches = collectTypesForDeclaration( this->typeRegistry, Type::Kind::Enum, enumDeclaration.name, enumDeclaration.source, &enumDeclaration, thisQualified, this->currentPackageName );
				TypeSharedPointer existingEnum = declaredEnumMatches.empty() ? nullptr : declaredEnumMatches.front();
				if( existingEnum != nullptr && existingEnum->kind == Type::Kind::Enum ) {
					EnumTypeSharedPointer existingEnumType = std::static_pointer_cast<EnumType>( existingEnum );
					if( existingEnumType->astDeclaration != nullptr ) {
						existingEnumType->astDeclaration = &enumDeclaration;
						if( existingEnumType->package.empty() ) {
							existingEnumType->package = this->currentPackageName;
						}
						if( existingEnumType->qualified.empty() ) {
							existingEnumType->qualified = thisQualified;
						}
						this->registerDeclaredTypeNames( existingEnum, enumDeclaration.name, thisQualified, parentQualified );
						break;
					}
				}
				EnumTypeSharedPointer enumType;
				TypeSharedPointer syntheticEnum = findAdoptableSyntheticType( this->typeRegistry, Type::Kind::Enum, enumDeclaration.name, thisQualified, this->currentPackageName );
				if( syntheticEnum != nullptr && syntheticEnum->kind == Type::Kind::Enum ) {
					enumType = std::static_pointer_cast<EnumType>( syntheticEnum );
				}
				else {
					enumType = std::make_shared<EnumType>( enumDeclaration.name );
				}
				enumType->astDeclaration = &enumDeclaration;
				if( enumType->package.empty() ) {
					enumType->package = this->currentPackageName;
				}
				if( enumType->qualified.empty() ) {
					enumType->qualified = thisQualified;
				}
				this->registerDeclaredTypeNames( enumType, enumDeclaration.name, thisQualified, parentQualified );
				break;
			}
			case ast::Node::Kind::InterfaceDeclaration: {
				ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
				std::string thisQualified = buildQualified( interfaceDeclaration.name );
				std::vector<TypeSharedPointer> declaredInterfaceMatches = collectTypesForDeclaration( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, interfaceDeclaration.source, &interfaceDeclaration, thisQualified, this->currentPackageName );
				TypeSharedPointer existingInterface = declaredInterfaceMatches.empty() ? nullptr : declaredInterfaceMatches.front();
				if( existingInterface != nullptr && existingInterface->kind == Type::Kind::Interface ) {
					InterfaceTypeSharedPointer existingInterfaceType = std::static_pointer_cast<InterfaceType>( existingInterface );
					if( existingInterfaceType->astDeclaration != nullptr ) {
						existingInterfaceType->astDeclaration = &interfaceDeclaration;
						if( existingInterfaceType->package.empty() ) {
							existingInterfaceType->package = this->currentPackageName;
						}
						if( existingInterfaceType->qualified.empty() ) {
							existingInterfaceType->qualified = thisQualified;
						}
						if( existingInterfaceType->genericParameters.empty() ) {
							for( ast::nodes::GenericParameterSharedPointer& genericParameter : interfaceDeclaration.genericParameters ) {
								GenericParameterTypeSharedPointer genericParameterType = std::make_shared<GenericParameterType>( genericParameter->name );
								existingInterfaceType->genericParameters.push_back( genericParameterType );
							}
						}
						this->registerDeclaredTypeNames( existingInterface, interfaceDeclaration.name, thisQualified, parentQualified );
						for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : interfaceDeclaration.nestedDeclarations ) {
							this->registerTypeDeclaration( nestedDeclaration, thisQualified );
						}
						break;
					}
				}
				InterfaceTypeSharedPointer interfaceType;
				TypeSharedPointer syntheticInterface = findAdoptableSyntheticType( this->typeRegistry, Type::Kind::Interface, interfaceDeclaration.name, thisQualified, this->currentPackageName );
				if( syntheticInterface != nullptr && syntheticInterface->kind == Type::Kind::Interface ) {
					interfaceType = std::static_pointer_cast<InterfaceType>( syntheticInterface );
				}
				else {
					interfaceType = std::make_shared<InterfaceType>( interfaceDeclaration.name );
				}
				interfaceType->astDeclaration = &interfaceDeclaration;
				if( interfaceType->package.empty() ) {
					interfaceType->package = this->currentPackageName;
				}
				if( interfaceType->qualified.empty() ) {
					interfaceType->qualified = thisQualified;
				}
				if( interfaceType->genericParameters.empty() ) {
					for( ast::nodes::GenericParameterSharedPointer& genericParameter : interfaceDeclaration.genericParameters ) {
						interfaceType->genericParameters.push_back( std::make_shared<GenericParameterType>( genericParameter->name ) );
					}
				}
				this->registerDeclaredTypeNames( interfaceType, interfaceDeclaration.name, thisQualified, parentQualified );
				for( ast::nodes::DeclarationSharedPointer& nestedDeclaration : interfaceDeclaration.nestedDeclarations ) {
					this->registerTypeDeclaration( nestedDeclaration, thisQualified );
				}
				break;
			}
			case ast::Node::Kind::TraitDeclaration: {
				ast::nodes::TraitDeclaration& traitDeclaration = static_cast<ast::nodes::TraitDeclaration&>( *declaration );
				std::string thisQualified = buildQualified( traitDeclaration.name );
				std::vector<TypeSharedPointer> declaredTraitMatches = collectTypesForDeclaration( this->typeRegistry, Type::Kind::Trait, traitDeclaration.name, traitDeclaration.source, &traitDeclaration, thisQualified, this->currentPackageName );
				TypeSharedPointer existingTrait = declaredTraitMatches.empty() ? nullptr : declaredTraitMatches.front();
				if( existingTrait != nullptr && existingTrait->kind == Type::Kind::Trait ) {
					TraitTypeSharedPointer existingTraitType = std::static_pointer_cast<TraitType>( existingTrait );
					if( existingTraitType->astDeclaration != nullptr ) {
						existingTraitType->astDeclaration = &traitDeclaration;
						if( existingTraitType->package.empty() ) {
							existingTraitType->package = this->currentPackageName;
						}
						if( existingTraitType->qualified.empty() ) {
							existingTraitType->qualified = thisQualified;
						}
						this->registerDeclaredTypeNames( existingTrait, traitDeclaration.name, thisQualified, parentQualified );
						break;
					}
				}
				TraitTypeSharedPointer traitType;
				TypeSharedPointer syntheticTrait = findAdoptableSyntheticType( this->typeRegistry, Type::Kind::Trait, traitDeclaration.name, thisQualified, this->currentPackageName );
				if( syntheticTrait != nullptr && syntheticTrait->kind == Type::Kind::Trait ) {
					traitType = std::static_pointer_cast<TraitType>( syntheticTrait );
				}
				else {
					traitType = std::make_shared<TraitType>( traitDeclaration.name );
				}
				traitType->astDeclaration = &traitDeclaration;
				if( traitType->package.empty() ) {
					traitType->package = this->currentPackageName;
				}
				if( traitType->qualified.empty() ) {
					traitType->qualified = thisQualified;
				}
				this->registerDeclaredTypeNames( traitType, traitDeclaration.name, thisQualified, parentQualified );
				break;
			}
			default: {
				break;
			}
		}
	}
	
	bool substitutionMapIsSelfReferential( const std::unordered_map<std::string, TypeSharedPointer>& substitutionMap ) {
		for( const std::pair<const std::string, TypeSharedPointer>& entry : substitutionMap ) {
			if( entry.second == nullptr ) {
				continue;
			}
			const std::string valueText = entry.second->toString();
			std::string token;
			for( size_t index = 0; index <= valueText.size(); ++index ) {
				char character = index < valueText.size() ? valueText[index] : '\0';
				bool tokenCharacter = std::isalnum( static_cast<unsigned char>( character ) ) != 0 || character == '_';
				if( tokenCharacter ) {
					token.push_back( character );
				}
				else {
					if( token.empty() == false && substitutionMap.find( token ) != substitutionMap.end() ) {
						return true;
					}
					token.clear();
				}
			}
		}
		return false;
	}
	
	std::vector<SymbolSharedPointer> Analyzer::preferLocalModuleSymbols( const std::string& identifierName, const std::vector<SymbolSharedPointer>& candidates ) const {
		if( candidates.size() <= 1 || this->currentSourceFile_.empty() ) {
			return candidates;
		}
		std::vector<SymbolSharedPointer> localCandidates;
		std::unordered_set<std::string> localCandidateKeys;
		for( const SymbolSharedPointer& candidate : candidates ) {
			if( candidate != nullptr && candidate->source != nullptr && candidate->source->filename == this->currentSourceFile_ ) {
				std::string candidateKey = fmt::format( "{}#{}#{}#{}",
					candidate->name,
					candidate->source->filename,
					candidate->source->location != nullptr ? candidate->source->location->line : -1,
					candidate->typeref != nullptr ? candidate->typeref->toString() : "" );
				if( localCandidateKeys.insert( candidateKey ).second ) {
					localCandidates.push_back( candidate );
				}
			}
		}
		if( localCandidates.empty() == false ) {
			return localCandidates;
		}
		std::unordered_map<std::string, std::unordered_set<std::string>>::const_iterator originIterator = this->currentImportOrigins_.find( identifierName );
		if( originIterator != this->currentImportOrigins_.end() ) {
			std::vector<SymbolSharedPointer> importedCandidates;
			std::unordered_set<std::string> importedCandidateKeys;
			for( const SymbolSharedPointer& candidate : candidates ) {
				if( candidate != nullptr && candidate->source != nullptr &&
					originIterator->second.count( candidate->source->filename ) > 0 ) {
					std::string candidateKey = fmt::format( "{}#{}#{}#{}",
						candidate->name,
						candidate->source->filename,
						candidate->source->location != nullptr ? candidate->source->location->line : -1,
						candidate->typeref != nullptr ? candidate->typeref->toString() : "" );
					if( importedCandidateKeys.insert( candidateKey ).second ) {
						importedCandidates.push_back( candidate );
					}
				}
			}
			if( importedCandidates.empty() == false ) {
				return importedCandidates;
			}
		}
		return candidates;
	}
	
	bool Analyzer::isKnownGenericParameterName( const std::string& name ) const {
		for( const std::pair<const std::string, TypeSharedPointer>& typeEntry : this->typeRegistry.getUserTypes() ) {
			if( typeEntry.second == nullptr ) {
				continue;
			}
			if( typeEntry.second->kind == Type::Kind::Class ) {
				ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( typeEntry.second );
				for( const TypeSharedPointer& genericParam : classType->genericParameters ) {
					if( genericParam != nullptr && genericParam->name == name ) {
						return true;
					}
				}
			}
			else if( typeEntry.second->kind == Type::Kind::Struct ) {
				StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( typeEntry.second );
				for( const TypeSharedPointer& genericParam : structType->genericParameters ) {
					if( genericParam != nullptr && genericParam->name == name ) {
						return true;
					}
				}
			}
			else if( typeEntry.second->kind == Type::Kind::Interface ) {
				InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( typeEntry.second );
				for( const TypeSharedPointer& genericParam : interfaceType->genericParameters ) {
					if( genericParam != nullptr && genericParam->name == name ) {
						return true;
					}
				}
			}
			else if( typeEntry.second->kind == Type::Kind::Enum ) {
				EnumTypeSharedPointer enumType = std::static_pointer_cast<EnumType>( typeEntry.second );
				for( const TypeSharedPointer& genericParam : enumType->genericParameters ) {
					if( genericParam != nullptr && genericParam->name == name ) {
						return true;
					}
				}
			}
			else if( typeEntry.second->kind == Type::Kind::Function ) {
				FunctionTypeSharedPointer funcType = std::static_pointer_cast<FunctionType>( typeEntry.second );
				for( const std::string& genericName : funcType->genericParameterNames ) {
					if( genericName == name ) {
						return true;
					}
				}
			}
		}
		return false;
	}
	
	static std::string typeDeclarationSourceFile( const TypeSharedPointer& type ) {
		if( type == nullptr ) {
			return "";
		}
		if( type->kind == Type::Kind::Class ) {
			ClassType* classType = static_cast<ClassType*>( type.get() );
			if( classType->astDeclaration != nullptr && classType->astDeclaration->source != nullptr ) {
				return classType->astDeclaration->source->filename;
			}
			return "";
		}
		if( type->kind == Type::Kind::Interface ) {
			InterfaceType* interfaceType = static_cast<InterfaceType*>( type.get() );
			if( interfaceType->astDeclaration != nullptr && interfaceType->astDeclaration->source != nullptr ) {
				return interfaceType->astDeclaration->source->filename;
			}
			return "";
		}
		if( type->kind == Type::Kind::Struct ) {
			StructType* structType = static_cast<StructType*>( type.get() );
			if( structType->astDeclaration != nullptr && structType->astDeclaration->source != nullptr ) {
				return structType->astDeclaration->source->filename;
			}
			return "";
		}
		if( type->kind == Type::Kind::Enum ) {
			EnumType* enumType = static_cast<EnumType*>( type.get() );
			if( enumType->astDeclaration != nullptr && enumType->astDeclaration->source != nullptr ) {
				return enumType->astDeclaration->source->filename;
			}
			return "";
		}
		if( type->kind == Type::Kind::Trait ) {
			TraitType* traitType = static_cast<TraitType*>( type.get() );
			if( traitType->astDeclaration != nullptr && traitType->astDeclaration->source != nullptr ) {
				return traitType->astDeclaration->source->filename;
			}
			return "";
		}
		return "";
	}
	
	/**
	 * @brief Reports whether a lexical scope is owned by a user type whose nested names participate
	 *        in enclosing-scope visibility.
	 *
	 * Every type declaration (class, struct, enum, interface, trait and impl block) pushes the
	 * single Scope::Kind::Class kind and stores its own semantic type in classType; the owner kind
	 * is therefore read from the type rather than the scope kind.
	 *
	 * Parameters:
	 * - scope: Scope node to inspect; may be nullptr.
	 *
	 * Returns:
	 * True when the scope carries a Class/Struct/Enum/Interface/Trait owner type.
	 */
	static bool scopeIsTypeOwnerScope( const ScopeSharedPointer& scope ) {
		if( scope == nullptr || scope->kind() != Scope::Kind::Class || scope->classType == nullptr ) {
			return false;
		}
		switch( scope->classType->kind ) {
			case Type::Kind::Class:
			case Type::Kind::Struct:
			case Type::Kind::Enum:
			case Type::Kind::Interface:
			case Type::Kind::Trait:
				return true;
			default:
				return false;
		}
	}

	/**
	 * @brief Ranks a same-file type candidate by its enclosing lexical scope.
	 *
	 * A nested type whose qualified name is `<enclosing-qualified>.<name>` for one of the active
	 * class scopes is the strongest match, followed by a top-level type of the same package.
	 *
	 * Parameters:
	 * - candidate: Registry type being ranked.
	 * - shortName: Bare name being resolved (last segment when the source spelling is dotted).
	 * - enclosingQualifiedPrefixes: Qualified names of the active class scopes, innermost first.
	 *
	 * Returns:
	 * A rank where 3 is an enclosing nested match, 2 is a top-level match, and 1 is another nested type.
	 */
	static int fileScopedTypeRank( const TypeSharedPointer& candidate, const std::string& shortName, const std::vector<std::string>& enclosingQualifiedPrefixes ) {
		if( candidate == nullptr ) {
			return 0;
		}
		if( candidate->qualified.empty() == false ) {
			for( const std::string& enclosingPrefix : enclosingQualifiedPrefixes ) {
				if( candidate->qualified == fmt::format( "{}.{}", enclosingPrefix, shortName ) ) {
					return 3;
				}
			}
			if( candidate->qualified == shortName ) {
				return 2;
			}
			if( candidate->package.empty() == false &&
				candidate->qualified == fmt::format( "{}.{}", candidate->package, shortName ) ) {
				return 2;
			}
		}
		return 1;
	}
	
	/**
	 * @brief Deterministically orders two file-scoped candidates of equal rank.
	 *
	 * Parameters:
	 * - candidate: New candidate.
	 * - current: Currently preferred candidate, or nullptr.
	 * - candidateRank: Rank of the new candidate.
	 * - currentRank: Rank of the current candidate.
	 *
	 * Returns:
	 * True when the new candidate should replace the current one.
	 */
	static bool fileScopedCandidatePreferred( const TypeSharedPointer& candidate, const TypeSharedPointer& current, int candidateRank, int currentRank ) {
		if( current == nullptr ) {
			return true;
		}
		if( candidateRank != currentRank ) {
			return candidateRank > currentRank;
		}
		std::string candidateSortName = candidate->qualified.empty() ? candidate->name : candidate->qualified;
		std::string currentSortName = current->qualified.empty() ? current->name : current->qualified;
		return candidateSortName < currentSortName;
	}
	
	/**
	 * @brief Reports whether a type kind is a user-declared compound type.
	 *
	 * Parameters:
	 * - kind: Type kind to test.
	 *
	 * Returns:
	 * True for class, struct, enum, interface, and trait types.
	 */
	static bool isUserCompoundTypeKind( Type::Kind kind ) {
		return kind == Type::Kind::Class || kind == Type::Kind::Struct || kind == Type::Kind::Enum ||
			kind == Type::Kind::Interface || kind == Type::Kind::Trait;
	}
	
	TypeSharedPointer Analyzer::resolveTypeForDeclaration( Type::Kind expectedKind, const std::string& declarationName, const lookup::SourceSharedPointer& declarationSource, const void* declarationIdentity ) {
		return lookupTypeForDeclaration(
			this->typeRegistry, expectedKind, declarationName, declarationSource, declarationIdentity
		);
	}

	TypeSharedPointer Analyzer::resolveTypeByName( const std::string& name ) const {
		return this->resolveTypeName( name, std::string() );
	}
	
	TypeSharedPointer Analyzer::resolveTypeByNameInFile( const std::string& name, const std::string& sourceFileName ) const {
		return this->resolveTypeName( name, sourceFileName );
	}
	
	TypeSharedPointer Analyzer::resolveTypeName( const std::string& name, const std::string& explicitSourceFile ) const {
		if( name.empty() ) {
			return nullptr;
		}
		const bool isDottedName = name.find( '.' ) != std::string::npos;
		TypeSharedPointer globalType = this->typeRegistry.lookupType( name );
		std::string activeSourceFile = explicitSourceFile.empty() ? this->currentSourceFile_ : explicitSourceFile;
		if( activeSourceFile.empty() ) {
			return globalType;
		}
		bool globallyUniqueNonCompound = globalType != nullptr && isUserCompoundTypeKind( globalType->kind ) == false;
		bool compilerBuiltinPlaceholder =
			globalType != nullptr &&
			isUserCompoundTypeKind( globalType->kind ) &&
			typeDeclarationAstIdentity( globalType ) == nullptr &&
			globalType->package.empty() &&
			( globalType->qualified.empty() || globalType->qualified.find( '.' ) == std::string::npos );
		if( isDottedName == false && ( globallyUniqueNonCompound || compilerBuiltinPlaceholder ) ) {
			return globalType;
		}
		const ModuleImportScope* activeScope = nullptr;
		if( explicitSourceFile.empty() == false ) {
			std::unordered_map<std::string, ModuleImportScope>::const_iterator scopeIterator = this->moduleImportScopes_.find( activeSourceFile );
			if( scopeIterator != this->moduleImportScopes_.end() ) {
				activeScope = &scopeIterator->second;
			}
		}
		std::string originLookupName = name;
		if( isDottedName ) {
			originLookupName = name.substr( 0, name.find( '.' ) );
		}
		const std::unordered_set<std::string>* activeOrigins = nullptr;
		if( explicitSourceFile.empty() ) {
			std::unordered_map<std::string, std::unordered_set<std::string>>::const_iterator originIterator = this->currentImportOrigins_.find( originLookupName );
			if( originIterator != this->currentImportOrigins_.end() ) {
				activeOrigins = &originIterator->second;
			}
		}
		else if( activeScope != nullptr ) {
			std::unordered_map<std::string, std::unordered_set<std::string>>::const_iterator originIterator = activeScope->origins.find( originLookupName );
			if( originIterator != activeScope->origins.end() ) {
				activeOrigins = &originIterator->second;
			}
		}
		if( globalType == nullptr && isDottedName == false && this->registeredTypeShortNames_.count( name ) == 0 ) {
			return nullptr;
		}
		std::vector<std::string> enclosingQualifiedPrefixes;
		if( explicitSourceFile.empty() || explicitSourceFile == this->currentSourceFile_ ) {
			ScopeSharedPointer scopeCursor = this->currentScope;
			while( scopeCursor != nullptr ) {
				if( scopeIsTypeOwnerScope( scopeCursor ) &&
					scopeCursor->classType->qualified.empty() == false ) {
					enclosingQualifiedPrefixes.push_back( scopeCursor->classType->qualified );
				}
				scopeCursor = scopeCursor->parent();
			}
		}
		TypeSharedPointer sameFileBest;
		TypeSharedPointer originBest;
		int sameFileBestRank = 0;
		int originBestRank = 0;
		std::unordered_set<Type*> seenSameFile;
		std::unordered_set<Type*> seenOrigins;
		std::string rankShortName = name;
		if( isDottedName ) {
			rankShortName = name.substr( name.rfind( '.' ) + 1 );
		}
		std::string dottedSuffix;
		if( isDottedName ) {
			dottedSuffix = "." + name;
		}
		auto candidateMatchesRequestedName = [&]( const TypeSharedPointer& candidate ) -> bool {
			if( candidate == nullptr ) {
				return false;
			}
			if( candidate->name == name ) {
				return true;
			}
			if( isDottedName == false ) {
				return false;
			}
			if( candidate->qualified == name ) {
				return true;
			}
			return candidate->qualified.size() > dottedSuffix.size() &&
				candidate->qualified.compare( candidate->qualified.size() - dottedSuffix.size(), dottedSuffix.size(), dottedSuffix ) == 0;
		};
		for( const std::pair<const std::string, TypeSharedPointer>& typeEntry : this->typeRegistry.getUserTypes() ) {
			const TypeSharedPointer& candidate = typeEntry.second;
			if( candidate == nullptr || candidateMatchesRequestedName( candidate ) == false ||
				isUserCompoundTypeKind( candidate->kind ) == false ) {
				continue;
			}
			std::string candidateSourceFile = typeDeclarationSourceFile( candidate );
			if( candidateSourceFile.empty() ) {
				continue;
			}
			if( candidateSourceFile == activeSourceFile && seenSameFile.insert( candidate.get() ).second ) {
				int candidateRank = fileScopedTypeRank( candidate, rankShortName, enclosingQualifiedPrefixes );
				if( fileScopedCandidatePreferred( candidate, sameFileBest, candidateRank, sameFileBestRank ) ) {
					sameFileBest = candidate;
					sameFileBestRank = candidateRank;
				}
			}
			if( activeOrigins != nullptr && activeOrigins->count( candidateSourceFile ) > 0 &&
				seenOrigins.insert( candidate.get() ).second ) {
				int candidateRank = fileScopedTypeRank( candidate, rankShortName, std::vector<std::string>() );
				if( fileScopedCandidatePreferred( candidate, originBest, candidateRank, originBestRank ) ) {
					originBest = candidate;
					originBestRank = candidateRank;
				}
			}
		}
		if( sameFileBest != nullptr ) {
			return sameFileBest;
		}
		if( originBest != nullptr ) {
			return originBest;
		}
		// The global short-name slot remains the final fallback. The compiler merges prelude,
		// primitive OOP wrappers (for example `F64`) and re-exported package symbols into one
		// registry, and package initializer origins point at the re-exporter rather than the
		// declaring submodule, so suppressing this slot would reject legitimate globally visible
		// types. Cross-module declaration leakage is prevented at the declaration lookup boundary
		// (`lookupTypeForDeclaration`) and by the same-file/origin preference above, which always
		// wins over this fallback whenever a correct scoped candidate exists.
		return globalType;
	}
	
	TypeSharedPointer Analyzer::resolveType( const ast::nodes::TypeNodeSharedPointer& typeNode ) {
		if( typeNode == nullptr ) {
			return nullptr;
		}
		switch( typeNode->kind ) {
			case ast::Node::Kind::SimpleType: {
				ast::nodes::SimpleTypeNode& simpleTypeNode = static_cast<ast::nodes::SimpleTypeNode&>( *typeNode );
				TypeSharedPointer resolvedType;
				std::string typeNodeSourceFile;
				if( simpleTypeNode.source != nullptr ) {
					typeNodeSourceFile = simpleTypeNode.source->filename;
				}
				// Lazy member population can resolve another module's type nodes while the
				// analyzer's current file is unset or still points at the triggering module.
				// Always resolve against the type node's own declaring file in that case.
				if( typeNodeSourceFile.empty() == false && typeNodeSourceFile != this->currentSourceFile_ ) {
					resolvedType = this->resolveTypeByNameInFile( simpleTypeNode.name, typeNodeSourceFile );
				}
				else {
					resolvedType = this->resolveTypeByName( simpleTypeNode.name );
				}
				if( resolvedType == nullptr && simpleTypeNode.name == qualname::identifier::SelfType && this->currentScope->isInsideClass() ) {
					return this->currentScope->classType;
				}
				if( resolvedType == nullptr && ( this->currentGenericParameterNames.count( simpleTypeNode.name ) > 0 || this->isKnownGenericParameterName( simpleTypeNode.name ) ) && simpleTypeNode.name.size() == 1 && simpleTypeNode.name[0] >= 'A' && simpleTypeNode.name[0] <= 'Z' ) {
					GenericParameterTypeSharedPointer genericType = std::make_shared<GenericParameterType>( simpleTypeNode.name );
					this->typeRegistry.registerType( simpleTypeNode.name, genericType );
					resolvedType = genericType;
				}
				if( resolvedType == nullptr ) {
					std::string unknownTypeErrorMessage = fmt::format( "unknown type \"{}\"", simpleTypeNode.name );
					if( simpleTypeNode.name.size() == 1 && simpleTypeNode.name[0] >= 'A' && simpleTypeNode.name[0] <= 'Z' ) {
						std::string genericHint = fmt::format( "if \"{}\" is a type parameter, declare it on the function signature, e.g. <{}>", simpleTypeNode.name, simpleTypeNode.name );
						this->diagnostic.error( typeNode->source, unknownTypeErrorMessage, genericHint );
					}
					else {
						this->diagnostic.error( typeNode->source, unknownTypeErrorMessage );
					}
					return this->typeRegistry.getError();
				}
				return resolvedType;
			}
			case ast::Node::Kind::GenericType: {
				ast::nodes::GenericTypeNode& genericTypeNode = static_cast<ast::nodes::GenericTypeNode&>( *typeNode );
				if( this->completionPosition != nullptr && genericTypeNode.source != nullptr && this->completionPosition->location != nullptr ) {
					if( this->completionPosition->location->line == genericTypeNode.source->location->line &&
						this->completionPosition->location->column >= genericTypeNode.source->location->column ) {
						this->collectScopeCompletions( "", genericTypeNode.source );
					}
				}
				if( genericTypeNode.name == qualname::classes::generator::Name && genericTypeNode.typeArguments.size() == 1 ) {
					TypeSharedPointer innerType = this->resolveType( genericTypeNode.typeArguments[0] );
					return innerType ? this->typeRegistry.makeGenerator( innerType ) : this->typeRegistry.getError();
				}
				if( genericTypeNode.name == qualname::classes::future::Name && genericTypeNode.typeArguments.size() == 1 ) {
					TypeSharedPointer innerType = this->resolveType( genericTypeNode.typeArguments[0] );
					return innerType ? this->typeRegistry.makeFuture( innerType ) : this->typeRegistry.getError();
				}
				if( genericTypeNode.name == "Union" ) {
					std::vector<TypeSharedPointer> resolvedUnionTypes;
					for( ast::nodes::TypeNodeSharedPointer& argumentNode : genericTypeNode.typeArguments ) {
						resolvedUnionTypes.push_back( this->resolveType( argumentNode ) );
					}
					return this->typeRegistry.makeUnion( std::move( resolvedUnionTypes ) );
				}
				TypeSharedPointer baseType = this->typeRegistry.lookupType( genericTypeNode.name );
				if( baseType == nullptr ) {
					return this->typeRegistry.getError();
				}
				std::vector<TypeSharedPointer> typeArguments;
				for( ast::nodes::TypeNodeSharedPointer& argumentNode : genericTypeNode.typeArguments ) {
					typeArguments.push_back( this->resolveType( argumentNode ) );
				}
				std::string monomorphizedName = fmt::format( "{}<", genericTypeNode.name );
				for( size_t index=0; index<typeArguments.size(); index++ ) {
					if( index > 0 ) {
						monomorphizedName+= ",";
					}
					monomorphizedName+= typeArguments[index] ? typeArguments[index]->toString() : "?";
				}
				monomorphizedName+= ">";
				std::string qualifiedMonomorphizedName;
				if( baseType->qualified.empty() == false ) {
					qualifiedMonomorphizedName = fmt::format( "{}<", baseType->qualified );
					for( size_t qIdx = 0; qIdx < typeArguments.size(); qIdx++ ) {
						if( qIdx > 0 ) {
							qualifiedMonomorphizedName+= ",";
						}
						if( typeArguments[qIdx] && typeArguments[qIdx]->qualified.empty() == false ) {
							qualifiedMonomorphizedName+= typeArguments[qIdx]->qualified;
						}
						else {
							qualifiedMonomorphizedName+= typeArguments[qIdx] ? typeArguments[qIdx]->toString() : "?";
						}
					}
					qualifiedMonomorphizedName+= ">";
				}
				TypeSharedPointer existingType = this->typeRegistry.lookupType( monomorphizedName );
				if( existingType ) {
					if( existingType->kind == Type::Kind::Class && baseType->kind == Type::Kind::Class ) {
						ClassTypeSharedPointer existingClass = std::static_pointer_cast<ClassType>( existingType );
						ClassTypeSharedPointer cachedBaseClass = std::static_pointer_cast<ClassType>( baseType );
						bool interfacesIncomplete = existingClass->interfaces.size() < cachedBaseClass->interfaces.size();
						bool methodsIncomplete = existingClass->methods.empty() && cachedBaseClass->methods.empty() == false;
						if( interfacesIncomplete == false && methodsIncomplete == false ) {
							return existingType;
						}
					}
					else {
						if( existingType->kind == Type::Kind::Interface ) {
							this->populateInterfaceMethods( std::static_pointer_cast<InterfaceType>( existingType ) );
						}
						return existingType;
					}
				}
				std::function<TypeSharedPointer(TypeSharedPointer,const std::unordered_map<std::string,TypeSharedPointer>&)> substituteType = [&]( TypeSharedPointer targetType, const std::unordered_map<std::string,TypeSharedPointer>& substitutionMap ) -> TypeSharedPointer {
					if( targetType == nullptr ) {
						return targetType;
					}
					if( targetType->kind == Type::Kind::GenericParameter ) {
						std::unordered_map<std::string,TypeSharedPointer>::const_iterator it = substitutionMap.find( targetType->name );
						if( it != substitutionMap.end() ) {
							return it->second;
						}
						return targetType;
					}
					if( targetType->kind == Type::Kind::Optional ) {
						return this->typeRegistry.makeOptional( substituteType( std::static_pointer_cast<OptionalType>( targetType )->inner, substitutionMap ) );
					}
					if( targetType->kind == Type::Kind::Array ) {
						ArrayTypeSharedPointer arrayType = std::static_pointer_cast<ArrayType>( targetType );
						return this->typeRegistry.makeArray( substituteType( arrayType->elementType, substitutionMap ) );
					}
					if( targetType->kind == Type::Kind::Future ) {
						return this->typeRegistry.makeFuture( substituteType( std::static_pointer_cast<FutureType>( targetType )->innerType, substitutionMap ) );
					}
					if( targetType->kind == Type::Kind::Generator ) {
						return this->typeRegistry.makeGenerator( substituteType( std::static_pointer_cast<GeneratorType>( targetType )->yieldType, substitutionMap ) );
					}
					if( targetType->kind == Type::Kind::Reference ) {
						ReferenceTypeSharedPointer referenceType = std::static_pointer_cast<ReferenceType>( targetType );
						return this->typeRegistry.makeReference( substituteType( referenceType->inner, substitutionMap ), referenceType->isMutable );
					}
					if( targetType->kind == Type::Kind::Pointer ) {
						PointerTypeSharedPointer pointerType = std::static_pointer_cast<PointerType>( targetType );
						return this->typeRegistry.makePointer( substituteType( pointerType->inner, substitutionMap ), pointerType->isMutable );
					}
					if( targetType->kind == Type::Kind::Function ) {
						FunctionTypeSharedPointer functionType = std::static_pointer_cast<FunctionType>( targetType );
						std::vector<TypeSharedPointer> substitutedParameters;
						for( TypeSharedPointer& parameter : functionType->parameterTypes ) {
							substitutedParameters.push_back( substituteType( parameter, substitutionMap ) );
						}
						return this->typeRegistry.makeFunction( substitutedParameters, substituteType( functionType->returnType, substitutionMap ), functionType->isVariadic );
					}
					if( targetType->kind == Type::Kind::Callable ) {
						CallableTypeSharedPointer callableType = std::static_pointer_cast<CallableType>( targetType );
						std::vector<TypeSharedPointer> substitutedParameters;
						for( TypeSharedPointer& parameter : callableType->parameterTypes ) {
							substitutedParameters.push_back( substituteType( parameter, substitutionMap ) );
						}
						return this->typeRegistry.makeCallable( substituteType( callableType->returnType, substitutionMap ), substitutedParameters );
					}
					if( targetType->kind == Type::Kind::Class || targetType->kind == Type::Kind::Interface || targetType->kind == Type::Kind::Struct ) {
						std::string baseTypeName;
						std::vector<TypeSharedPointer> genericParameters;
						std::unordered_map<std::string,TypeSharedPointer> currentSubstitutions;
						if( targetType->kind == Type::Kind::Class ) {
							ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( targetType );
							if( classType->astDeclaration == nullptr ) {
								return targetType;
							}
							baseTypeName = classType->astDeclaration->name;
							genericParameters = classType->genericParameters;
							currentSubstitutions = classType->typeSubstitutions;
						}
						else if( targetType->kind == Type::Kind::Interface ) {
							InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( targetType );
							if( interfaceType->astDeclaration == nullptr ) {
								return targetType;
							}
							baseTypeName = interfaceType->astDeclaration->name;
							genericParameters = interfaceType->genericParameters;
							currentSubstitutions = interfaceType->typeSubstitutions;
						}
						else {
							StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( targetType );
							if( structType->astDeclaration == nullptr ) {
								return targetType;
							}
							baseTypeName = structType->astDeclaration->name;
							genericParameters = structType->genericParameters;
							currentSubstitutions = structType->typeSubstitutions;
						}
						if( genericParameters.empty() && currentSubstitutions.empty() ) {
							return targetType;
						}
						std::vector<TypeSharedPointer> effectiveArguments;
						bool hasChanges = false;
						TypeSharedPointer baseTypeLookup = this->typeRegistry.lookupType( baseTypeName );
						if( baseTypeLookup == nullptr ) {
							return targetType;
						}
						std::vector<TypeSharedPointer> baseGenericParameters;
						if( baseTypeLookup->kind == Type::Kind::Class ) {
							baseGenericParameters = std::static_pointer_cast<ClassType>( baseTypeLookup )->genericParameters;
						}
						else if( baseTypeLookup->kind == Type::Kind::Interface ) {
							baseGenericParameters = std::static_pointer_cast<InterfaceType>( baseTypeLookup )->genericParameters;
						}
						else if( baseTypeLookup->kind == Type::Kind::Struct ) {
							baseGenericParameters = std::static_pointer_cast<StructType>( baseTypeLookup )->genericParameters;
						}
						for( TypeSharedPointer& gp : baseGenericParameters ) {
							std::unordered_map<std::string,TypeSharedPointer>::iterator sit = currentSubstitutions.find( gp->name );
							TypeSharedPointer oldArgument = ( sit != currentSubstitutions.end() ) ? sit->second : gp;
							TypeSharedPointer newArgument = substituteType( oldArgument, substitutionMap );
							if( newArgument != oldArgument ) {
								hasChanges = true;
							}
							effectiveArguments.push_back( newArgument );
						}
						if( hasChanges == false ) {
							return targetType;
						}
						std::string newMonomorphizedName = fmt::format( "{}<", baseTypeName );
						for( size_t i=0; i<effectiveArguments.size(); i++ ) {
							if( i > 0 ) newMonomorphizedName+= ",";
							newMonomorphizedName+= effectiveArguments[i] ? effectiveArguments[i]->toString() : "?";
						}
						newMonomorphizedName+= ">";
						std::string newQualifiedMonoName;
						if( baseTypeLookup->qualified.empty() == false ) {
							newQualifiedMonoName = fmt::format( "{}<", baseTypeLookup->qualified );
							for( size_t i = 0; i < effectiveArguments.size(); i++ ) {
								if( i > 0 ) newQualifiedMonoName+= ",";
								if( effectiveArguments[i] && effectiveArguments[i]->qualified.empty() == false ) {
									newQualifiedMonoName+= effectiveArguments[i]->qualified;
								}
								else {
									newQualifiedMonoName+= effectiveArguments[i] ? effectiveArguments[i]->toString() : "?";
								}
							}
							newQualifiedMonoName+= ">";
						}
 						TypeSharedPointer existingMono = this->typeRegistry.lookupType( newMonomorphizedName );
 						if( existingMono ) {
 							return existingMono;
 						}
 						if( targetType->kind == Type::Kind::Interface ) {
 							InterfaceTypeSharedPointer baseInterface = std::static_pointer_cast<InterfaceType>( baseTypeLookup );
 							InterfaceTypeSharedPointer monoInterface = std::make_shared<InterfaceType>( newMonomorphizedName );
 							monoInterface->package = baseInterface->package;
 							monoInterface->qualified = newQualifiedMonoName.empty() == false ? newQualifiedMonoName : newMonomorphizedName;
 							monoInterface->astDeclaration = baseInterface->astDeclaration;
 							std::unordered_map<std::string,TypeSharedPointer> newSubstMap;
 							for( size_t i = 0; i < baseGenericParameters.size(); ++i ) newSubstMap[baseGenericParameters[i]->name] = effectiveArguments[i];
 							monoInterface->typeSubstitutions = newSubstMap;
 							this->typeRegistry.registerType( newMonomorphizedName, monoInterface );
 							for( TypeSharedPointer& parentInterface : baseInterface->parentInterfaces ) {
 								monoInterface->parentInterfaces.push_back( substituteType( parentInterface, newSubstMap ) );
 							}
 							this->populateInterfaceMethods( baseInterface );
 							for( MethodInfo& methodInfo : baseInterface->methods ) {
 								MethodInfo substitutedMethod = methodInfo;
 								substitutedMethod.type = substituteType( methodInfo.type, newSubstMap );
 								monoInterface->methods.push_back( substitutedMethod );
 							}
 							monoInterface->methodOrder = baseInterface->methodOrder;
 							for( int methodIndex = 0; methodIndex < static_cast<int>( monoInterface->methods.size() ); methodIndex++ ) {
 								monoInterface->methods[methodIndex].interfaceTableIndex = methodIndex;
 							}
  							return monoInterface;
  						}
  					}
  					return targetType;
  				};
				if( baseType->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer baseClass = std::static_pointer_cast<ClassType>( baseType );
					std::unordered_map<std::string,TypeSharedPointer> substitutionMap;
					for( size_t i = 0; i < baseClass->genericParameters.size() && i < typeArguments.size(); i++ ) {
						substitutionMap[baseClass->genericParameters[i]->name] = typeArguments[i];
					}
					if( baseClass->astDeclaration ) {
						for( size_t i = 0; i < baseClass->astDeclaration->genericParameters.size() && i < typeArguments.size(); i++ ) {
							for( ast::nodes::TypeNodeSharedPointer& constraintNode : baseClass->astDeclaration->genericParameters[i]->constraints ) {
								TypeSharedPointer constraintType = this->resolveType( constraintNode );
								if( constraintType == nullptr || constraintType->kind != Type::Kind::Interface ) {
									continue;
								}
								bool satisfiesConstraint = false;
								if( typeArguments[i]->kind == Type::Kind::Class ) {
									ClassTypeSharedPointer argClass = std::static_pointer_cast<ClassType>( typeArguments[i] );
									for( TypeSharedPointer& iface : argClass->interfaces ) {
										if( iface->equals( constraintType ) ) {
											satisfiesConstraint = true;
											break;
										}
									}
								}
								if( satisfiesConstraint == false ) {
									std::string constraintErrorMessage = fmt::format( "type \"{}\" does not satisfy constraint \"{}\" on generic parameter \"{}\"", typeArguments[i]->name, constraintType->name, baseClass->astDeclaration->genericParameters[i]->name );
									this->diagnostic.error( genericTypeNode.source, constraintErrorMessage );
								}
							}
						}
					}
					ClassTypeSharedPointer monoClass = std::make_shared<ClassType>( monomorphizedName );
					monoClass->package = baseClass->package;
					monoClass->qualified = qualifiedMonomorphizedName.empty() == false ? qualifiedMonomorphizedName : monomorphizedName;
					monoClass->astDeclaration = baseClass->astDeclaration;
					monoClass->baseClass = substituteType( baseClass->baseClass, substitutionMap );
					for( TypeSharedPointer& iface : baseClass->interfaces ) monoClass->interfaces.push_back( substituteType( iface, substitutionMap ) );
 					monoClass->typeSubstitutions = substitutionMap;
 					this->typeRegistry.registerType( monomorphizedName, monoClass );
 					for( FieldInfo& field : baseClass->fields ) {
 						FieldInfo substitutedField = field;
 						substitutedField.type = substituteType( substitutedField.type, substitutionMap );
 						monoClass->fields.push_back( substitutedField );
 					}
 					for( MethodInfo& method : baseClass->methods ) {
 						MethodInfo substitutedMethod = method;
 						substitutedMethod.type = substituteType( substitutedMethod.type, substitutionMap );
 						monoClass->methods.push_back( substitutedMethod );
 					}
 					return monoClass;
				}
				if( baseType->kind == Type::Kind::Interface ) {
					InterfaceTypeSharedPointer baseInterface = std::static_pointer_cast<InterfaceType>( baseType );
					this->populateInterfaceMethods( baseInterface );
					std::unordered_map<std::string, TypeSharedPointer> substitutionMap;
					for( size_t i = 0; i < baseInterface->genericParameters.size() && i < typeArguments.size(); i++ ) {
						substitutionMap[baseInterface->genericParameters[i]->name] = typeArguments[i];
					}
					if( baseInterface->astDeclaration ) {
						for( size_t i = 0; i < baseInterface->astDeclaration->genericParameters.size() && i < typeArguments.size(); i++ ) {
							for( ast::nodes::TypeNodeSharedPointer& constraintNode : baseInterface->astDeclaration->genericParameters[i]->constraints ) {
								TypeSharedPointer constraintType = this->resolveType( constraintNode );
								if( constraintType == nullptr || constraintType->kind != Type::Kind::Interface ) {
									continue;
								}
								bool satisfiesConstraint = false;
								if( typeArguments[i]->kind == Type::Kind::Class ) {
									ClassTypeSharedPointer argClass = std::static_pointer_cast<ClassType>( typeArguments[i] );
									for( TypeSharedPointer& iface : argClass->interfaces ) {
										if( iface->equals( constraintType ) ) {
											satisfiesConstraint = true;
											break;
										}
									}
								}
								if( satisfiesConstraint == false ) {
									std::string constraintErrorMessage = fmt::format( "type \"{}\" does not satisfy constraint \"{}\" on generic parameter \"{}\"", typeArguments[i]->name, constraintType->name, baseInterface->astDeclaration->genericParameters[i]->name );
									this->diagnostic.error( genericTypeNode.source, constraintErrorMessage );
								}
							}
						}
					}
					InterfaceTypeSharedPointer monoInterface = std::make_shared<InterfaceType>( monomorphizedName );
					monoInterface->package = baseInterface->package;
					monoInterface->qualified = qualifiedMonomorphizedName.empty() == false ? qualifiedMonomorphizedName : monomorphizedName;
					monoInterface->astDeclaration = baseInterface->astDeclaration;
					monoInterface->typeSubstitutions = substitutionMap;
					this->typeRegistry.registerType( monomorphizedName, monoInterface );
					for( TypeSharedPointer& parentInterface : baseInterface->parentInterfaces ) {
						monoInterface->parentInterfaces.push_back( substituteType( parentInterface, substitutionMap ) );
					}
					for( MethodInfo& method : baseInterface->methods ) {
						MethodInfo substitutedMethod = method;
						substitutedMethod.type = substituteType( method.type, substitutionMap );
						monoInterface->methods.push_back( substitutedMethod );
					}
					monoInterface->methodOrder = baseInterface->methodOrder;
					for( int methodIndex = 0; methodIndex < static_cast<int>( monoInterface->methods.size() ); methodIndex++ ) {
						monoInterface->methods[methodIndex].interfaceTableIndex = methodIndex;
					}
					return monoInterface;
				}
				if( baseType->kind == Type::Kind::Struct ) {
					StructTypeSharedPointer baseStruct = std::static_pointer_cast<StructType>( baseType );
					std::unordered_map<std::string, TypeSharedPointer> substitutionMap;
					for( size_t i = 0; i < baseStruct->genericParameters.size() && i < typeArguments.size(); i++ ) {
						substitutionMap[baseStruct->genericParameters[i]->name] = typeArguments[i];
					}
					if( baseStruct->astDeclaration ) {
						for( size_t i = 0; i < baseStruct->astDeclaration->genericParameters.size() && i < typeArguments.size(); i++ ) {
							for( ast::nodes::TypeNodeSharedPointer& constraintNode : baseStruct->astDeclaration->genericParameters[i]->constraints ) {
								TypeSharedPointer constraintType = this->resolveType( constraintNode );
								if( constraintType == nullptr || constraintType->kind != Type::Kind::Interface ) {
									continue;
								}
								bool satisfiesConstraint = false;
								if( typeArguments[i]->kind == Type::Kind::Class ) {
									ClassTypeSharedPointer argClass = std::static_pointer_cast<ClassType>( typeArguments[i] );
									for( TypeSharedPointer& iface : argClass->interfaces ) {
										if( iface->equals( constraintType ) ) {
											satisfiesConstraint = true;
											break;
										}
									}
								}
								if( satisfiesConstraint == false ) {
									std::string constraintErrorMessage = fmt::format( "type \"{}\" does not satisfy constraint \"{}\" on generic parameter \"{}\"", typeArguments[i]->name, constraintType->name, baseStruct->astDeclaration->genericParameters[i]->name );
									this->diagnostic.error( genericTypeNode.source, constraintErrorMessage );
								}
							}
						}
					}
					StructTypeSharedPointer monoStruct = std::make_shared<StructType>( monomorphizedName );
					monoStruct->package = baseStruct->package;
					monoStruct->qualified = qualifiedMonomorphizedName.empty() == false ? qualifiedMonomorphizedName : monomorphizedName;
					monoStruct->astDeclaration = baseStruct->astDeclaration;
					monoStruct->typeSubstitutions = substitutionMap;
					this->typeRegistry.registerType( monomorphizedName, monoStruct );
					for( FieldInfo& field : baseStruct->fields ) {
						FieldInfo substitutedField = field;
						substitutedField.type = substituteType( field.type, substitutionMap );
						monoStruct->fields.push_back( substitutedField );
					}
					for( MethodInfo& method : baseStruct->methods ) {
						MethodInfo substitutedMethod = method;
						substitutedMethod.type = substituteType( method.type, substitutionMap );
						monoStruct->methods.push_back( substitutedMethod );
					}
					return monoStruct;
				}
				return baseType;
			}
			case ast::Node::Kind::ReferenceType: {
				ast::nodes::ReferenceTypeNode& referenceNode = static_cast<ast::nodes::ReferenceTypeNode&>( *typeNode );
				TypeSharedPointer innerType = this->resolveType( referenceNode.innerType );
				return innerType ? this->typeRegistry.makeReference( innerType, referenceNode.isMutable ) : this->typeRegistry.getError();
			}
			case ast::Node::Kind::PointerType: {
				ast::nodes::PointerTypeNode& pointerNode = static_cast<ast::nodes::PointerTypeNode&>( *typeNode );
				TypeSharedPointer innerType = this->resolveType( pointerNode.innerType );
				return innerType ? this->typeRegistry.makePointer( innerType, pointerNode.isMutable ) : this->typeRegistry.getError();
			}
			case ast::Node::Kind::ArrayType: {
				ast::nodes::ArrayTypeNode& arrayNode = static_cast<ast::nodes::ArrayTypeNode&>( *typeNode );
				TypeSharedPointer elementType = this->resolveType( arrayNode.elementType );
				return elementType ? this->typeRegistry.makeArray( elementType ) : this->typeRegistry.getError();
			}
			case ast::Node::Kind::TupleType: {
				ast::nodes::TupleTypeNode& tupleNode = static_cast<ast::nodes::TupleTypeNode&>( *typeNode );
				std::vector<TypeSharedPointer> elementTypes;
				for( ast::nodes::TypeNodeSharedPointer& elementNode : tupleNode.elements ) {
					TypeSharedPointer resolvedElement = this->resolveType( elementNode );
					elementTypes.push_back( resolvedElement ? resolvedElement : this->typeRegistry.getError() );
				}
				return this->typeRegistry.makeTuple( std::move( elementTypes ) );
			}
			case ast::Node::Kind::CallableType: {
				ast::nodes::CallableTypeNode& callableTypeNode = static_cast<ast::nodes::CallableTypeNode&>( *typeNode );
				std::vector<TypeSharedPointer> parameterTypes;
				for( ast::nodes::TypeNodeSharedPointer& parameterNode : callableTypeNode.parameterTypes ) {
					TypeSharedPointer resolvedParameter = this->resolveType( parameterNode );
					parameterTypes.push_back( resolvedParameter ? resolvedParameter : this->typeRegistry.getError() );
				}
				TypeSharedPointer returnType = this->resolveType( callableTypeNode.returnType );
				return this->typeRegistry.makeCallable( returnType ? returnType : this->typeRegistry.getVoid(), std::move( parameterTypes ) );
			}
			case ast::Node::Kind::FunctionType: {
				ast::nodes::FunctionTypeNode& functionTypeNode = static_cast<ast::nodes::FunctionTypeNode&>( *typeNode );
				std::vector<TypeSharedPointer> parameterTypes;
				for( ast::nodes::TypeNodeSharedPointer& parameterNode : functionTypeNode.parameterTypes ) {
					TypeSharedPointer resolvedParameter = this->resolveType( parameterNode );
					parameterTypes.push_back( resolvedParameter ? resolvedParameter : this->typeRegistry.getError() );
				}
				TypeSharedPointer returnType = this->resolveType( functionTypeNode.returnType );
				TypeSharedPointer functionType = this->typeRegistry.makeFunction( std::move( parameterTypes ), returnType ? returnType : this->typeRegistry.getVoid() );
				if( functionTypeNode.isExtern && functionType != nullptr && functionType->kind == Type::Kind::Function ) {
					std::static_pointer_cast<FunctionType>( functionType )->isExtern = true;
				}
				return functionType;
			}
			case ast::Node::Kind::OptionalType: {
				ast::nodes::OptionalTypeNode& optionalNode = static_cast<ast::nodes::OptionalTypeNode&>( *typeNode );
				TypeSharedPointer innerType = this->resolveType( optionalNode.innerType );
				return innerType ? this->typeRegistry.makeOptional( innerType ) : this->typeRegistry.getError();
			}
			case ast::Node::Kind::UnionType: {
				ast::nodes::UnionTypeNode& unionNode = static_cast<ast::nodes::UnionTypeNode&>( *typeNode );
				std::vector<TypeSharedPointer> resolvedUnionTypes;
				for( ast::nodes::TypeNodeSharedPointer& memberNode : unionNode.types ) {
					TypeSharedPointer resolvedMember = this->resolveType( memberNode );
					resolvedUnionTypes.push_back( resolvedMember ? resolvedMember : this->typeRegistry.getError() );
				}
				return this->typeRegistry.makeUnion( std::move( resolvedUnionTypes ) );
			}
			default:
				return this->typeRegistry.getError();
		}
	}
	
	std::string Analyzer::semanticTypeToRegistryName( const TypeSharedPointer& type ) {
		if( type == nullptr ) {
			return "?";
		}
		if( type->kind == Type::Kind::Integer ) {
			IntegerTypeSharedPointer intType = std::static_pointer_cast<IntegerType>( type );
			if( intType->isSigned ) {
				switch( intType->bitWidth ) {
					case 8: return qualname::classes::i8::Name;
					case 16: return qualname::classes::i16::Name;
					case 32: return qualname::classes::i32::Name;
					case 64: return qualname::classes::i64::Name;
					default: return qualname::classes::i64::Name;
				}
			}
			switch( intType->bitWidth ) {
				case 8: return qualname::classes::u8::Name;
				case 16: return qualname::classes::u16::Name;
				case 32: return qualname::classes::u32::Name;
				case 64: return qualname::classes::u64::Name;
				default: return qualname::classes::u64::Name;
			}
		}
		if( type->kind == Type::Kind::Float ) {
			FloatTypeSharedPointer floatType = std::static_pointer_cast<FloatType>( type );
			return floatType->bitWidth == 32 ? qualname::classes::f32::Name : qualname::classes::Float::Name;
		}
		if( type->kind == Type::Kind::String ) return qualname::classes::string::Name;
		if( type->kind == Type::Kind::Bool ) return qualname::classes::boolean::Name;
		if( type->kind == Type::Kind::Char ) return qualname::classes::Char::Name;
		if( type->kind == Type::Kind::Void ) return qualname::classes::Void::Name;
		return type->name;
	}
	
	TypeSharedPointer Analyzer::monomorphizeGenericType( const std::string& baseName, const std::vector<TypeSharedPointer>& typeArgs, const lookup::SourceSharedPointer& source ) {
		std::vector<ast::nodes::TypeNodeSharedPointer> argNodes;
		for( TypeSharedPointer typeArg : typeArgs ) {
			std::string argName = this->semanticTypeToRegistryName( typeArg );
			if( argName.empty() && typeArg != nullptr ) {
				argName = typeArg->toString();
			}
			if( typeArg != nullptr && argName.empty() == false && this->typeRegistry.lookupType( argName ) == nullptr ) {
				this->typeRegistry.registerType( argName, typeArg );
			}
			argNodes.push_back( std::make_shared<ast::nodes::SimpleTypeNode>( argName, source ) );
		}
		ast::nodes::TypeNodeSharedPointer genericNode = std::make_shared<ast::nodes::GenericTypeNode>( baseName, std::move( argNodes ), source );
		return this->resolveType( genericNode );
	}
	
	void Analyzer::validateAccessControl( const SymbolSharedPointer& symbol, const lookup::SourceSharedPointer& source ) {
		if( symbol == nullptr ) {
			return;
		}
		if( symbol->kind != Symbol::Kind::Field ) {
			return;
		}
		switch( symbol->access ) {
			case ast::AccessModifier::Private: {
				if( this->currentScope->isInsideClass() == false ) {
					std::string privateAccessErrorMessage = fmt::format( "cannot access private member \"{}\"", symbol->name );
					this->diagnostic.error( source, privateAccessErrorMessage );
				}
				break;
			}
			case ast::AccessModifier::Protect: {
				if( this->currentScope->isInsideClass() == false ) {
					std::string protectedAccessErrorMessage = fmt::format( "cannot access protect member \"{}\"", symbol->name );
					this->diagnostic.error( source, protectedAccessErrorMessage );
				}
				break;
			}
			default: {
				break;
			}
		}
	}
	
	void Analyzer::validateClassHierarchy( ast::nodes::ClassDeclaration& declaration, ClassTypeSharedPointer classType ) {
		TypeSharedPointer currentType = classType->baseClass;
		while( currentType && currentType->kind == Type::Kind::Class ) {
			if( currentType->equals( classType ) ) {
				std::string circularInheritanceErrorMessage = fmt::format( "circular inheritance detected for class \"{}\"", classType->name );
				this->diagnostic.error( declaration.source, circularInheritanceErrorMessage );
				break;
			}
			currentType = std::static_pointer_cast<ClassType>(currentType)->baseClass;
		}
	}
	
	void Analyzer::validateInterfaceImplementation( TypeSharedPointer implementationType, TypeSharedPointer interfaceType, const lookup::SourceSharedPointer& source ) {
		if( implementationType == nullptr || interfaceType == nullptr ) {
			return;
		}
		if( interfaceType->kind != Type::Kind::Interface ) {
			return;
		}
		InterfaceTypeSharedPointer interfaceDefinition = std::static_pointer_cast<InterfaceType>( interfaceType );
		ClassTypeSharedPointer classImplementation = std::dynamic_pointer_cast<ClassType>( implementationType );
		if( classImplementation == nullptr ) {
			return;
		}
		for( MethodInfo& method : interfaceDefinition->methods ) {
			FunctionTypeSharedPointer interfaceFunction = std::dynamic_pointer_cast<FunctionType>( method.type );
			bool found = false;
			bool nameExists = false;
			for( MethodInfo& implMethod : classImplementation->methods ) {
				if( implMethod.name != method.name ) {
					continue;
				}
				nameExists = true;
				if( interfaceFunction == nullptr || implMethod.type == nullptr ) {
					found = true;
					break;
				}
				FunctionTypeSharedPointer implFunction = std::dynamic_pointer_cast<FunctionType>( implMethod.type );
				if( implFunction == nullptr ) {
					found = true;
					break;
				}
				if( interfaceFunction->parameterTypes.size() != implFunction->parameterTypes.size() ) {
					continue;
				}
				bool returnTypeMatches = true;
				if( interfaceFunction->returnType && implFunction->returnType ) {
					returnTypeMatches = this->typeRegistry.isAssignable( interfaceFunction->returnType, implFunction->returnType );
					if( returnTypeMatches == false ) {
						std::string ifaceRetName = interfaceFunction->returnType->name;
						std::string implRetName = implFunction->returnType->name;
						size_t ifaceGenPos = ifaceRetName.find( '<' );
						size_t implGenPos = implRetName.find( '<' );
						std::string ifaceBaseName = ifaceGenPos != std::string::npos ? ifaceRetName.substr( 0, ifaceGenPos ) : ifaceRetName;
						std::string implBaseName = implGenPos != std::string::npos ? implRetName.substr( 0, implGenPos ) : implRetName;
						returnTypeMatches = ifaceBaseName == implBaseName;
					}
				}
				if( returnTypeMatches ) {
					found = true;
					break;
				}
			}
			if( found == false ) {
				if( nameExists == false ) {
					std::string missingMethodErrorMessage = fmt::format( "class \"{}\" does not implement method \"{}\" required by interface \"{}\"", classImplementation->name, method.name, interfaceDefinition->name );
					this->diagnostic.error( source, missingMethodErrorMessage );
				}
				else {
					std::string wrongSignatureErrorMessage = fmt::format( "method \"{}\" in class \"{}\" has wrong signature for interface \"{}\"", method.name, classImplementation->name, interfaceDefinition->name );
					this->diagnostic.error( source, wrongSignatureErrorMessage );
				}
			}
		}
	}
	
	TypeSharedPointer Analyzer::resolveTypeFromNode( const ast::nodes::TypeNodeSharedPointer& typeNode ) {
		return this->resolveType( typeNode );
	}
	
	TypeSharedPointer Analyzer::substituteGenerics( TypeSharedPointer type, const std::unordered_map<std::string, TypeSharedPointer>& substitutionMap ) {
		return this->substituteGenericParameters( std::move( type ), substitutionMap );
	}
	
	TypeSharedPointer Analyzer::substituteGenericParameters( TypeSharedPointer type, const std::unordered_map<std::string, TypeSharedPointer>& substitutionMap ) {
		if( type == nullptr || substitutionMap.empty() ) {
			return type;
		}
		if( type->kind == Type::Kind::GenericParameter ) {
			std::unordered_map<std::string, TypeSharedPointer>::const_iterator it = substitutionMap.find( type->name );
			if( it != substitutionMap.end() ) {
				return it->second;
			}
			return type;
		}
		if( type->kind == Type::Kind::Optional ) {
			TypeSharedPointer inner = this->substituteGenericParameters( std::static_pointer_cast<OptionalType>( type )->inner, substitutionMap );
			return this->typeRegistry.makeOptional( inner );
		}
		if( type->kind == Type::Kind::Array ) {
			ArrayTypeSharedPointer arrayType = std::static_pointer_cast<ArrayType>( type );
			return this->typeRegistry.makeArray( this->substituteGenericParameters( arrayType->elementType, substitutionMap ) );
		}
		if( type->kind == Type::Kind::Future ) {
			return this->typeRegistry.makeFuture( this->substituteGenericParameters( std::static_pointer_cast<FutureType>( type )->innerType, substitutionMap ) );
		}
		if( type->kind == Type::Kind::Generator ) {
			return this->typeRegistry.makeGenerator( this->substituteGenericParameters( std::static_pointer_cast<GeneratorType>( type )->yieldType, substitutionMap ) );
		}
		if( type->kind == Type::Kind::Reference ) {
			ReferenceTypeSharedPointer referenceType = std::static_pointer_cast<ReferenceType>( type );
			return this->typeRegistry.makeReference( this->substituteGenericParameters( referenceType->inner, substitutionMap ), referenceType->isMutable );
		}
		if( type->kind == Type::Kind::Pointer ) {
			PointerTypeSharedPointer pointerType = std::static_pointer_cast<PointerType>( type );
			return this->typeRegistry.makePointer( this->substituteGenericParameters( pointerType->inner, substitutionMap ), pointerType->isMutable );
		}
		if( type->kind == Type::Kind::Function ) {
			FunctionTypeSharedPointer functionType = std::static_pointer_cast<FunctionType>( type );
			std::vector<TypeSharedPointer> substitutedParams;
			for( TypeSharedPointer& paramType : functionType->parameterTypes ) {
				substitutedParams.push_back( this->substituteGenericParameters( paramType, substitutionMap ) );
			}
			return this->typeRegistry.makeFunction( substitutedParams, this->substituteGenericParameters( functionType->returnType, substitutionMap ), functionType->isVariadic );
		}
		if( type->kind == Type::Kind::Class || type->kind == Type::Kind::Interface || type->kind == Type::Kind::Struct ) {
			std::vector<TypeSharedPointer> genericParams;
			std::unordered_map<std::string, TypeSharedPointer> existingSubstitutions;
			std::string baseName;
			if( type->kind == Type::Kind::Class ) {
				ClassTypeSharedPointer classType = std::static_pointer_cast<ClassType>( type );
				genericParams = classType->genericParameters;
				existingSubstitutions = classType->typeSubstitutions;
				baseName = classType->astDeclaration != nullptr ? classType->astDeclaration->name : classType->name;
			}
			else if( type->kind == Type::Kind::Interface ) {
				InterfaceTypeSharedPointer interfaceType = std::static_pointer_cast<InterfaceType>( type );
				genericParams = interfaceType->genericParameters;
				existingSubstitutions = interfaceType->typeSubstitutions;
				baseName = interfaceType->astDeclaration != nullptr ? interfaceType->astDeclaration->name : interfaceType->name;
			}
			else {
				StructTypeSharedPointer structType = std::static_pointer_cast<StructType>( type );
				genericParams = structType->genericParameters;
				existingSubstitutions = structType->typeSubstitutions;
				baseName = structType->astDeclaration != nullptr ? structType->astDeclaration->name : structType->name;
			}
			std::vector<TypeSharedPointer> substitutedArgsSource;
			std::vector<TypeSharedPointer> substitutedArgs;
			if( genericParams.empty() ) {
				std::vector<ast::nodes::GenericParameterSharedPointer>* declarationParameters = nullptr;
				if( type->kind == Type::Kind::Class ) {
					ClassTypeSharedPointer classInstance = std::static_pointer_cast<ClassType>( type );
					if( classInstance->astDeclaration != nullptr ) {
						declarationParameters = &classInstance->astDeclaration->genericParameters;
					}
				}
				else if( type->kind == Type::Kind::Interface ) {
					InterfaceTypeSharedPointer interfaceInstance = std::static_pointer_cast<InterfaceType>( type );
					if( interfaceInstance->astDeclaration != nullptr ) {
						declarationParameters = &interfaceInstance->astDeclaration->genericParameters;
					}
				}
				else {
					StructTypeSharedPointer structInstance = std::static_pointer_cast<StructType>( type );
					if( structInstance->astDeclaration != nullptr ) {
						declarationParameters = &structInstance->astDeclaration->genericParameters;
					}
				}
				if( declarationParameters == nullptr || existingSubstitutions.empty() ) {
					return type;
				}
				for( const ast::nodes::GenericParameterSharedPointer& declaredParameter : *declarationParameters ) {
					std::unordered_map<std::string, TypeSharedPointer>::const_iterator boundIt = existingSubstitutions.find( declaredParameter->name );
					if( boundIt == existingSubstitutions.end() ) {
						return type;
					}
					substitutedArgsSource.push_back( boundIt->second );
				}
			}
			else {
				for( TypeSharedPointer& genericParam : genericParams ) {
					TypeSharedPointer current = genericParam;
					std::unordered_map<std::string, TypeSharedPointer>::const_iterator existingIt = existingSubstitutions.find( genericParam->name );
					if( existingIt != existingSubstitutions.end() ) {
						current = existingIt->second;
					}
					substitutedArgsSource.push_back( current );
				}
			}
			bool hasSubstitution = false;
			for( TypeSharedPointer& current : substitutedArgsSource ) {
				TypeSharedPointer substituted = this->substituteGenericParameters( current, substitutionMap );
				if( substituted != current ) {
					hasSubstitution = true;
				}
				substitutedArgs.push_back( substituted );
			}
			if( hasSubstitution == false ) {
				return type;
			}
			return this->monomorphizeGenericType( baseName, substitutedArgs, nullptr );
		}
		return type;
	}

}
