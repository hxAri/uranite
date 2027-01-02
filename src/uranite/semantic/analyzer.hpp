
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

#ifndef _URANITE_SEMANTIC_ANALYZER_HPP_
#define _URANITE_SEMANTIC_ANALYZER_HPP_

#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "uranite/ast/node.hpp"
#include "uranite/diagnostic/diagnostic.hpp"
#include "uranite/lookup/source.hpp"
#include "uranite/semantic/scope.hpp"
#include "uranite/semantic/symbol.hpp"
#include "uranite/semantic/typeref.hpp"

namespace uranite::semantic {
	
	/**
	 * @brief Represents a single completion suggestion in the IDE or editor integration.
	 * 
	 * This structure holds the necessary metadata for displaying and documenting
	 * code completion items during development.
	 */
	struct CompletionItem {
		
		std::string detail;
		std::string documentation;
		Symbol::Kind kind;
		std::string label;
		
		std::string insertText;
		int insertTextFormat = 1;
		
		uint32_t editRangeLine = 0;
		uint32_t editRangeStartColumn = 0;
		uint32_t editRangeEndColumn = 0;
		
		int sortPriority = 3;
		
		std::string autoImportText;
		int autoImportInsertLine = -1;
		std::string sourceFile;
		
		int resolveId = -1;
		bool isDocumentationResolved = true;
		
		CompletionItem(
			const std::string& label,
			Symbol::Kind kind,
			const std::string& detail = "",
			const std::string& documentation = ""
		) : detail( detail ),
			documentation( documentation ),
			kind( kind ),
			label( label ) {
		}
	
	};
	
	/**
	 * @brief Performs semantic analysis on the Abstract Syntax Tree (AST).
	 * 
	 * The Analyzer is responsible for type checking, scope management,
	 * object-oriented validation, and preparing the AST for code generation.
	 */
	class Analyzer {
		
		public:
			
			/**
			 * @brief Constructs an Analyzer with a reference to the diagnostic engine.
			 * @param diagnostic The diagnostic engine for reporting semantic errors.
			 */
			Analyzer( diagnostic::Engine& diagnostic );

			/**
			 * @brief RAII guard that pushes a semantic scope on construction and
			 *        always pops it on destruction, including early returns.
			 *
			 * The guard is a nested class so its constructor and destructor may use
			 * the private pushScope/popScope helpers. Instances must not outlive the
			 * Analyzer they were created with.
			 */
			class ScopeGuard {
				public:
					/**
					 * @brief Pushes a scope of the given kind onto the analyzer.
					 * @param analyzer Analyzer whose scope stack is managed.
					 * @param kind Scope kind to push.
					 */
					ScopeGuard( Analyzer& analyzer, Scope::Kind kind );

					/** @brief Pops the scope pushed by this guard. */
					~ScopeGuard();

					ScopeGuard( const ScopeGuard& ) = delete;
					ScopeGuard& operator=( const ScopeGuard& ) = delete;

				private:
					Analyzer& analyzer_;
			};

			/**
			 * @brief Entry point for analyzing an entire program.
			 * @param program The root node of the AST representing the program.
			 * @return True if analysis succeeded without fatal errors, false otherwise.
			 */
			bool analyze( ast::nodes::Program& program );
			
			/**
			 * @brief Gets the collection of gathered completion items for autocompletion.
			 * @return A constant reference to the vector of CompletionItems.
			 */
			const std::vector<CompletionItem>& completions() const {
				return this->completionItems;
			}
			
			/**
			 * @brief Sets the source position for which autocompletion should be generated.
			 * @param source The location in the source code.
			 */
			void setCompletionPosition( lookup::SourceSharedPointer source ) {
				this->completionPosition = source;
			}
			
			/** @brief Clears gathered completion items. */
			void clearCompletions() {
				this->completionItems.clear();
			}
			
			/** @brief Clears the completion trigger position. */
			void clearCompletionPosition() {
				this->completionPosition = nullptr;
			}
			
			void importModuleTypes( const std::unordered_map<std::string, TypeSharedPointer>& types );
			void importModuleSymbols( const std::unordered_map<std::string, std::vector<SymbolSharedPointer>>& symbols );
			void setModuleImportScopes( const std::unordered_map<std::string, ModuleImportScope>& moduleImportScopes );
			std::unordered_map<std::string, TypeSharedPointer> getRegisteredTypes() const;
			std::unordered_map<std::string, std::vector<SymbolSharedPointer>> getRegisteredSymbols() const;
			bool analyzeModuleRegistration( ast::nodes::Program& program );
			void preRegisterTypeStubs( ast::nodes::Program& program );
			
			/**
			 * @brief Accesses the type registry used by the analyzer.
			 * @return A reference to the Registry.
			 */
			Registry& types() {
				return this->typeRegistry;
			}
			
			/**
			 * @brief Accesses the type registry used by the analyzer (constant version).
			 * @return A constant reference to the Registry.
			 */
			const Registry& types() const {
				return this->typeRegistry;
			}
			
			ScopeSharedPointer globalScope() const {
				return this->globalScope_;
			}
			
			/** @brief Resolves an AST TypeNode to its semantic Type representation. */
			TypeSharedPointer resolveTypeFromNode( const ast::nodes::TypeNodeSharedPointer& typeNode );
			
			/**
			 * @brief Replaces generic parameter placeholders within a type by their concrete substitutions.
			 *
			 * This is the public entry point used by later compiler stages (such as HIR lowering) that
			 * need to reason about the instantiated form of a parameter or return type.
			 * @param type The possibly-generic type to instantiate.
			 * @param substitutionMap Mapping of generic parameter names to their concrete types.
			 * @return The substituted type, or the original type when no substitution applies.
			 */
			TypeSharedPointer substituteGenerics( TypeSharedPointer type, const std::unordered_map<std::string, TypeSharedPointer>& substitutionMap );
		
		private:
			
			/**
			 * @brief Analyzes an assignment statement.
			 * @param statement The assignment statement node.
			 */
			void analyzeAssignStatement( ast::nodes::AssignStatement& statement );
			
			/**
			 * @brief Resolves types and validates a binary expression.
			 * @param expression The binary expression node.
			 * @return The resolved TypeSharedPointer of the operation.
			 */
			TypeSharedPointer analyzeBinaryExpression( ast::nodes::BinaryExpression& expression );
			
			/**
			 * @brief Resolves types for a function or constructor call.
			 * @param expression The call expression node.
			 * @return The return type of the call.
			 */
			TypeSharedPointer analyzeCallExpression( ast::nodes::CallExpression& expression );
			TypeSharedPointer substituteGenericParameters( TypeSharedPointer type, const std::unordered_map<std::string, TypeSharedPointer>& substitutionMap );
			
			/**
			 * @brief Analyzes a class declaration and its members.
			 * @param declaration The class declaration node.
			 */
			void analyzeClassDeclaration( ast::nodes::ClassDeclaration& declaration );
			
			/**
			 * @brief Dispatches a generic declaration to its specific analyzer method.
			 * @param declaration The declaration shared pointer.
			 */
			void analyzeDeclaration( ast::nodes::DeclarationSharedPointer& declaration );
			
			/**
			 * @brief Analyzes an enumeration declaration.
			 * @param declaration The enum declaration node.
			 */
			void analyzeEnumDeclaration( ast::nodes::EnumDeclaration& declaration );
			
			/**
			 * @brief Dispatches a generic expression to its specific analyzer method.
			 * @param expression The expression shared pointer.
			 * @return The resolved type of the expression.
			 */
			TypeSharedPointer analyzeExpression( ast::nodes::ExpressionSharedPointer& expression );
			
			/**
			 * @brief Analyzes a for-loop statement.
			 * @param statement The for-loop statement node.
			 */
			void analyzeForStatement( ast::nodes::ForStatement& statement );
			
			/**
			 * @brief Analyzes a function declaration, including parameters and body.
			 * @param declaration The function declaration node.
			 */
			void analyzeFunctionDeclaration( ast::nodes::FunctionDeclaration& declaration );
			
			/**
			 * @brief Resolves an identifier to a symbol in the current scope.
			 * @param expression The identifier expression node.
			 * @return The type associated with the identifier.
			 */
			TypeSharedPointer analyzeIdentifierExpression( ast::nodes::IdentifierExpression& expression );
			
			/**
			 * @brief Detects a runtime (non-symbol) function value flowing into a Callable target,
			 *        which strict Function <-> Callable narrowing rejects (only compile-time
			 *        Uranite free/static function symbols, lambdas, method references, None, and
			 *        existing Callable values may convert to Callable).
			 * @param targetType The expected Callable target type.
			 * @param valueExpression The value expression being converted.
			 * @param valueType The analyzed type of the value expression.
			 * @return True when the conversion must be rejected.
			 */
			bool isRejectedCallableConversion( const TypeSharedPointer& targetType, const ast::nodes::ExpressionSharedPointer& valueExpression, const TypeSharedPointer& valueType );
			
			/**
			 * @brief Recursively determines whether sourceType may narrow to targetType
			 *        when targetType is a Callable. Allowed sources are an existing
			 *        Callable assignable to targetType, an Optional whose inner type
			 *        passes this check, or a Union containing at least one member
			 *        that is a Callable assignable to targetType.
			 * @param sourceType The analyzed type of the source value.
			 * @param targetType The expected Callable target type.
			 * @return True when the source may narrow to the target Callable.
			 */
			bool isCallableNarrowingCompatible( const TypeSharedPointer& sourceType, const TypeSharedPointer& targetType );
			
			/**
			 * @brief Detects forbidden implicit narrowing: expectedType is a Callable
			 *        while actualType is an Optional or Union. Such sources must use an
			 *        explicit `as Callable<...>` cast to convert.
			 * @param expectedType The expected (target) type.
			 * @param actualType The analyzed type of the source value.
			 * @return True when the source would implicitly narrow to the Callable target.
			 */
			bool isForbiddenImplicitCallableNarrowing( const TypeSharedPointer& expectedType, const TypeSharedPointer& actualType );
			
			/**
			 * @brief Compatibility check used at argument/assignment/return sites:
			 *        true iff not forbidden and (Registry::isAssignable or
			 *        isCallableSymbolAssignable accepts the conversion).
			 * @param expectedType The expected (target) type.
			 * @param argumentExpression The argument expression, or nullptr when not applicable.
			 * @param actualType The analyzed type of the source value.
			 * @return True when the conversion is implicitly acceptable.
			 */
			bool isExpectedTypeCompatibleWithArgument( const TypeSharedPointer& expectedType, const ast::nodes::ExpressionSharedPointer& argumentExpression, const TypeSharedPointer& actualType );
			
			/**
			 * @brief Explicit compile-time-symbol Function -> Callable conversion check.
			 *        Registry::isAssignable deliberately rejects Function -> Callable; this
			 *        helper is used only at semantic expression-checking sites after the
			 *        source is proven to be a compile-time non-extern Uranite function
			 *        symbol, a lambda, or an existing Callable value.
			 * @param targetType The expected Callable target type.
			 * @param valueExpression The value expression being converted, or nullptr when
			 *        the caller already verified a compile-time function symbol.
			 * @param valueType The analyzed type of the value expression.
			 * @return True when the conversion is a legal compile-time-symbol conversion.
			 */
			bool isCallableSymbolAssignable( const TypeSharedPointer& targetType, const ast::nodes::ExpressionSharedPointer& valueExpression, const TypeSharedPointer& valueType );
			
			/**
			 * @brief Analyzes an if-conditional statement.
			 * @param statement The if-statement node.
			 */
			void analyzeIfStatement( ast::nodes::IfStatement& statement );
			
			/**
			 * @brief Analyzes an interface implementation block.
			 * @param declaration The implement declaration node.
			 */
			void analyzeImplementDeclaration( ast::nodes::ImplementDeclaration& declaration );
			
			/**
			 * @brief Analyzes an array or collection indexing expression.
			 * @param expression The index expression node.
			 * @return The type of the element being accessed.
			 */
			TypeSharedPointer analyzeIndexExpression( ast::nodes::IndexExpression& expression );
			
			/**
			 * @brief Analyzes an interface declaration.
			 * @param declaration The interface declaration node.
			 */
			void analyzeInterfaceDeclaration( ast::nodes::InterfaceDeclaration& declaration );
			
			/**
			 * @brief Analyzes a match (switch-like) statement.
			 * @param statement The match statement node.
			 */
			void analyzeMatchStatement( ast::nodes::MatchStatement& statement );
			
			/**
			 * @brief Resolves a member access expression (e.g., object.property).
			 * @param expression The member access expression node.
			 * @return The type of the member.
			 */
			TypeSharedPointer analyzeMemberAccessExpression( ast::nodes::MemberAccessExpression& expression );
			
			/**
			 * @brief Resolves a builtin metadata member access into its compile-time String value.
			 * @param expression The member access expression node.
			 * @param receiverType The resolved type of the accessed receiver.
			 * @return The String type holding the metadata value.
			 */
			TypeSharedPointer analyzeMetadataMemberAccess( ast::nodes::MemberAccessExpression& expression, TypeSharedPointer receiverType );
			
			/**
			 * @brief Resolves a method call expression.
			 * @param expression The method call expression node.
			 * @return The return type of the method.
			 */
			TypeSharedPointer analyzeMethodCallExpression( ast::nodes::MethodCallExpression& expression );
			
			/**
			 * @brief Analyzes a return statement and validates it against the current function's return type.
			 * @param statement The return statement node.
			 */
			void analyzeReturnStatement( ast::nodes::ReturnStatement& statement );
			
			/**
			 * @brief Dispatches a generic statement to its specific analyzer method.
			 * @param statement The statement shared pointer.
			 */
			void analyzeStatement( ast::nodes::StatementSharedPointer& statement );
			
			/**
			 * @brief Analyzes a struct declaration.
			 * @param declaration The struct declaration node.
			 */
			void analyzeStructDeclaration( ast::nodes::StructDeclaration& declaration );
			
			/**
			 * @brief Analyzes a trait declaration.
			 * @param declaration The trait declaration node.
			 */
			void analyzeTraitDeclaration( ast::nodes::TraitDeclaration& declaration );
			
			/**
			 * @brief Analyzes a type alias declaration.
			 * @param declaration The type alias declaration node.
			 */
			void analyzeTypeAliasDeclaration( ast::nodes::TypeAliasDeclaration& declaration );
			
			/**
			 * @brief Validates and resolves a unary expression.
			 * @param expression The unary expression node.
			 * @return The resulting type of the expression.
			 */
			TypeSharedPointer analyzeUnaryExpression( ast::nodes::UnaryExpression& expression );
			
			/**
			 * @brief Analyzes an unsafe code block.
			 * @param statement The unsafe block statement node.
			 */
			void analyzeUnsafeBlockStatement( ast::nodes::UnsafeBlockStatement& statement );
			
			/**
			 * @brief Analyzes a variable declaration statement.
			 * @param statement The variable statement node.
			 */
			void analyzeVariableStatement( ast::nodes::VariableStatement& statement );
			
			/**
			 * @brief Analyzes a while-loop statement.
			 * @param statement The while-statement node.
			 */
			void analyzeWhileStatement( ast::nodes::WhileStatement& statement );
			
			/**
			 * @brief Generates a Virtual Method Table (VTable) for the given class.
			 * @param classType The class type to process.
			 */
			void buildVTable( ClassTypeSharedPointer classType );
			
			/**
			 * @brief Scans the current scope chain to provide completion suggestions.
			 * @param prefix The partial identifier typed so far, used for edit range calculation.
			 * @param triggerSource The source location where completion was triggered.
			 */
			void collectScopeCompletions( const std::string& prefix, const lookup::SourceSharedPointer& triggerSource );
			
			/**
			 * @brief Collects member completion items for a given type (fields, methods, variants).
			 * @param type The type whose members should be suggested.
			 * @param triggerSource The source location where completion was triggered.
			 */
			void collectTypeCompletions( TypeSharedPointer type, const lookup::SourceSharedPointer& triggerSource );
			
			/**
			 * @brief Builds a snippet string with tab stops for a function's parameters.
			 * @param funcType The function type containing parameter names and types.
			 * @return A snippet-formatted string, e.g. "(${1:x}, ${2:y})$0".
			 */
			std::string buildSnippetForFunction( const FunctionTypeSharedPointer& funcType );
			
			/**
			 * @brief Calculates the memory offsets and size for a class.
			 * @param classType The class type to process.
			 */
			void computeMemoryLayout( ClassTypeSharedPointer classType );
			
			/**
			 * @brief Reports whether the given member name is a builtin metadata field.
			 * @param name The member name to check.
			 * @return True when the name is `__name__`, `__package__`, or `__qualified__`.
			 */
			bool isReservedMetadataName( const std::string& name ) const;
			
			/**
			 * @brief Removes the current scope and returns to the parent scope.
			 */
			void popScope();
			
			/**
			 * @brief Populates a class type's fields, base class, interfaces, and method signatures from its AST.
			 * @param classType The class type to populate.
			 */
			void populateClassMembers( ClassTypeSharedPointer classType );
			
			/**
			 * @brief Populates an interface type's generic params, parent interfaces, and method signatures.
			 * @param interfaceType The interface type to populate.
			 */
			void populateInterfaceMethods( InterfaceTypeSharedPointer interfaceType );
			
			/**
			 * @brief Populates a struct type's fields and method signatures from its AST.
			 * @param structType The struct type to populate.
			 */
			void populateStructFields( StructTypeSharedPointer structType );
			
			/**
			 * @brief Creates a new scope level.
			 * @param kind The category of scope to be created.
			 */
			void pushScope( Scope::Kind kind );
			
			/*
			 * Returns true when a promoted constructor parameter would
			 * duplicate a field of the class, a trait-provided field, or an
			 * inherited field from any ancestor class.
			 */
			bool promotedFieldConflicts( const ClassTypeSharedPointer& classType, const std::string& fieldName );
			
			/**
			 * @brief Reports an error for every promoted parameter declared outside a constructor.
			 * @param declaration The function declaration whose parameters are validated.
			 */
			void validateConstructorPromotion( ast::nodes::FunctionDeclaration& declaration );
			
			/**
			 * @brief Reports an error for parameters declared on a property.
			 * @param declaration The property declaration whose parameters are validated.
			 */
			void validatePropertyDeclaration( ast::nodes::FunctionDeclaration& declaration );
			
			/**
			 * @brief Reports an error when a property is used as an assignment target.
			 * @param expression The member access used as the assignment target.
			 */
			void rejectPropertyAssignment( ast::nodes::MemberAccessExpression& expression );
			
			/**
			 * @brief Reports an error when a property is invoked with call syntax.
			 * @param methodInformation The resolved method metadata.
			 * @param methodName The member name as written at the call site.
			 * @param source The call source location.
			 * @return True when the member is a property and a diagnostic was emitted.
			 */
			bool rejectPropertyCall( const MethodInfo& methodInformation, const std::string& methodName, const lookup::SourceSharedPointer& source );
			
			/**
			 * @brief Collects the fields a constructor initializes, directly or through control-flow bodies.
			 * @param constructor The constructor function declaration to scan.
			 * @param initializedFieldNames Set updated with promoted parameters and `self.field` assignment targets.
			 */
			void collectConstructorInitializedFields( ast::nodes::FunctionDeclaration& constructor, std::unordered_set<std::string>& initializedFieldNames );
			
			/**
			 * @brief Performs the first pass registration of type declarations.
			 * @param declaration The declaration shared pointer.
			 */
			void registerTypeDeclaration( ast::nodes::DeclarationSharedPointer& declaration, const std::string& parentQualified = "" );
			
			/**
			 * @brief Resolves a high-level AST type node into a semantic Type.
			 * @param typeNode The AST node representing the type.
			 * @return The resolved TypeSharedPointer.
			 */
			TypeSharedPointer resolveType( const ast::nodes::TypeNodeSharedPointer& typeNode );

		public:
			/**
			 * @brief Looks up a type in the registry by its string identifier.
			 * @param name The name of the type.
			 * @return The resolved TypeSharedPointer.
			 */
			TypeSharedPointer resolveTypeByName( const std::string& name ) const;
			
			/**
			 * @brief Resolves a type name using the import scope of an explicit source file.
			 *
			 * Lazy member population and early registration passes can resolve type nodes
			 * while the analyzer's current source file is unset. Type nodes still carry
			 * their own source location, so this helper performs the same same-file and
			 * import-origin lookup as resolveTypeByName using that file's module scope.
			 *
			 * Parameters:
			 * - name: Short type name referenced by the type node.
			 * - sourceFileName: Absolute or module-keyed file name owning the reference.
			 *
			 * Returns:
			 * The type declared in or imported by `sourceFileName`, or the global
			 * short-name registry entry when no file-specific match exists.
			 */
			TypeSharedPointer resolveTypeByNameInFile( const std::string& name, const std::string& sourceFileName ) const;
			
			/**
			 * @brief Resolves the canonical type bound to a specific type declaration AST node.
			 *
			 * Unlike resolveTypeByName, this never consults the global bare-name slot in a way
			 * that can return an unrelated same-named declaration from another package or outer
			 * scope. AST identity is authoritative; declaring file and qualified identity are
			 * used as fallbacks. Intended for lowering passes that own the exact declaration node.
			 *
			 * Parameters:
			 * - expectedKind: Semantic kind of the declared type.
			 * - declarationName: Bare declaration name.
			 * - declarationSource: Source span of the declaration; may be null.
			 * - declarationIdentity: Address of the declaration AST node; may be null.
			 *
			 * Returns:
			 * The canonical registered type for the declaration, or nullptr when unavailable.
			 */
			TypeSharedPointer resolveTypeForDeclaration( Type::Kind expectedKind, const std::string& declarationName, const lookup::SourceSharedPointer& declarationSource, const void* declarationIdentity );
		
		private:
			/**
			 * @brief Single cohesive implementation behind name and file-scoped type resolution.
			 *
			 * Performs one deterministic scan of the user type registry, preferring, in order,
			 * a type declared in the active/explicit source file that matches the enclosing
			 * type scope, a top-level type from that file, and then a type whose declaring file
			 * is listed in the active import origins. Dotted outer-relative spellings such as
			 * `Outer.State` match qualified identities ending in `.<name>` and use the first
			 * segment for import-origin lookup, so two packages' same-relative nested names never
			 * resolve through one another's global slot. The global short-name slot is consulted
			 * only as the final fallback so it can never override a correct scoped match.
			 *
			 * Parameters:
			 * - name: Short or dotted type name referenced by the source.
			 * - explicitSourceFile: Type-node source file to resolve against; when empty the
			 *   analyzer's current source file and live import origins are used.
			 *
			 * Returns:
			 * The best matching type, the global registry entry for builtins/prelude, or nullptr.
			 */
			TypeSharedPointer resolveTypeName( const std::string& name, const std::string& explicitSourceFile ) const;
			
			/**
			 * @brief Registers the registry keys that expose one declared type.
			 *
			 * Top-level declarations are bound to their unqualified short name. Nested
			 * declarations are only bound to their fully qualified and package-relative names so
			 * they cannot clobber the global short-name slot shared by same-named nested types.
			 *
			 * Parameters:
			 * - type: Declared type instance to register.
			 * - shortName: Declaration's bare name.
			 * - thisQualified: Fully qualified name built for the declaration.
			 * - parentQualified: Qualified name of the enclosing type, empty for top-level.
			 */
			void registerDeclaredTypeNames(
				const TypeSharedPointer& type,
				const std::string& shortName,
				const std::string& thisQualified,
				const std::string& parentQualified
			);
			
			TypeSharedPointer monomorphizeGenericType( const std::string& baseName, const std::vector<TypeSharedPointer>& typeArgs, const lookup::SourceSharedPointer& source );
			
			std::string semanticTypeToRegistryName( const TypeSharedPointer& type );
			
			/**
			 * @brief Validates access modifiers (public, private, etc.) for a symbol access.
			 * @param symbol The symbol being accessed.
			 * @param source The source location of the access.
			 */
			void validateAccessControl( const SymbolSharedPointer& symbol, const lookup::SourceSharedPointer& source );
			
			/**
			 * @brief Validates the integrity of a class's inheritance hierarchy.
			 * @param declaration The class declaration AST node.
			 * @param classType The resolved semantic class type.
			 */
			void validateClassHierarchy( ast::nodes::ClassDeclaration& declaration, ClassTypeSharedPointer classType );
			
			/**
			 * @brief Ensures that a type correctly implements all methods of an interface.
			 * @param implementationType The type attempting the implementation.
			 * @param interfaceType The interface being implemented.
			 * @param source The source location of the implementation.
			 */
			void validateInterfaceImplementation( TypeSharedPointer implementationType, TypeSharedPointer interfaceType, const lookup::SourceSharedPointer& source );
			
			/**
			 * @brief Reports a user declaration that collides with a builtin metadata name.
			 * @param name The declared identifier name.
			 * @param source The source location of the declaration.
			 */
			void validateReservedMetadataName( const std::string& name, const lookup::SourceSharedPointer& source );
			
			/** @brief The position in the source code where code completion was triggered. */
			lookup::SourceSharedPointer completionPosition;
			
			/** @brief A list of available completion items discovered during analysis. */
			std::vector<CompletionItem> completionItems;
			
			/** @brief The types that are currently allowed to be thrown/raised in the current context. */
			std::vector<TypeSharedPointer> currentExceptionTypes;
			
			/** @brief The expected return type of the function currently being analyzed. */
			TypeSharedPointer currentReturnType;
			
			/** @brief Expected type hint used for target-typed expression resolution (e.g. method references). */
			TypeSharedPointer expectedTypeHint;
			
			ScopeSharedPointer currentScope;
			ScopeSharedPointer globalScope_;
			
			/** @brief Reference to the diagnostic engine for reporting errors and warnings. */
			diagnostic::Engine& diagnostic;
			
			/** @brief Flag indicating if the analysis is currently inside an asynchronous function. */
			bool isInsideAsyncFunction = false;
			
			/** @brief Flag indicating if the analysis is currently within a try-catch block. */
			bool isInsideTryBlock = false;
			
			/** @brief The current package name during analysis. */
			std::string currentPackageName;
			
			/** @brief Set of generic parameter names valid in the current declaration context. */
			std::unordered_set<std::string> currentGenericParameterNames;
			
			/** @brief Checks if a name is a known generic parameter of any registered type or function. */
			bool isKnownGenericParameterName( const std::string& name ) const;
			
			/**
			 * @brief Prefers symbols declared in, or imported by, the module currently being analyzed.
			 * @param identifierName The identifier being resolved.
			 * @param candidates All symbols resolved for that identifier name.
			 * @return The preferred subset when non-empty, otherwise the original candidates.
			 */
			std::vector<SymbolSharedPointer> preferLocalModuleSymbols( const std::string& identifierName, const std::vector<SymbolSharedPointer>& candidates ) const;
			
			/** @brief The registry containing all known primitive and user-defined types. */
			Registry typeRegistry;
			
			std::unordered_map<std::string, ModuleImportScope> moduleImportScopes_;
			std::string currentSourceFile_;
			std::unordered_map<std::string, std::unordered_set<std::string>> currentImportOrigins_;
			std::unordered_set<std::string> userImportedIdentifiers_;
			/**
			 * @brief Bare names of every user type declared by or imported into this analyzer.
			 *
			 * Lets name resolution skip the full registry scan for identifiers that cannot name a
			 * user type (ordinary variables and functions), avoiding quadratic scans on the
			 * identifier-expression hot path.
			 */
			std::unordered_set<std::string> registeredTypeShortNames_;
			bool isInUserCode_ = false;
			bool isAnalyzingAssignTarget_ = false;
			
	};
	
} // namespace uranite::semantic

#endif // end _URANITE_SEMANTIC_ANALYZER_HPP_
