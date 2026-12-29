
//
// @author hxAri (hxari)
// @create 13-06-2026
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

#ifndef _URANITE_IR_MIR_LOWERING_HPP_
#define _URANITE_IR_MIR_LOWERING_HPP_

#include <deque>
#include <memory>
#include <stack>
#include <string>
#include <unordered_set>

#include "uranite/diagnostic/diagnostic.hpp"
#include "uranite/ir/hir.hpp"
#include "uranite/ir/mir.hpp"
#include "uranite/semantic/typeref.hpp"

namespace uranite::ir::mir {
	
	/** @brief Lowers HIR tree into MIR control-flow graph with basic blocks. */
	class MIRLowering {
	public:
		
		MIRLowering( diagnostic::Engine& diagnosticEngine, const semantic::Registry* typeRegistry = nullptr );
		
		/** @brief Lowers an entire HIR module into an MIR module. */
		std::shared_ptr<MIRModuleDefinition> lower( hir::HIRModule& hirModule );
	
	private:
		
		// Declaration lowering
		void lowerFunctionDefinition( hir::HIRFunctionDefinition& hirFunction );
		void lowerNestedFunction( hir::HIRFunctionDefinition& hirNested );
		void lowerGlobalInitializer(
			const std::string& globalName,
			const std::string& functionName,
			const hir::HIRNodeSharedPointer& initializerExpression
		);
		void lowerClassDefinition( hir::HIRClassDefinition& hirClass );
		void lowerStructDefinition( hir::HIRStructDefinition& hirStruct );
		void lowerEnumMethodDefinitions( hir::HIREnumDefinition& hirEnum );
		
		// Statement lowering — emits instructions into current block
		void lowerStatement( const hir::HIRNodeSharedPointer& hirStatement );
		void lowerBlock( hir::HIRBlock& hirBlock );
		void lowerIf( hir::HIRIf& hirIf );
		void lowerLoop( hir::HIRLoop& hirLoop );
		void lowerMatch( hir::HIRMatch& hirMatch );
		void lowerSwitch( hir::HIRSwitch& hirSwitch );
		void lowerTryCatch( hir::HIRTryCatch& hirTryCatch );
		std::vector<std::string> collectExceptionCandidateNames( const semantic::TypeSharedPointer& handlerType );
		void lowerDefer( hir::HIRDefer& hirDefer );
		
		// Expression lowering — returns variable holding result
		MIRVariableIdentifier lowerExpression( const hir::HIRNodeSharedPointer& hirExpression );
		
		/**
		 * @brief Wraps a compile-time Uranite free/static function symbol into a Callable closure
		 *        cell: emits a deduplicated-by-site adaptor thunk `_UR_fn_adapt_N(explicit..., ptr
		 *        %__env_unused)` forwarding to the real function, then a MakeClosure instruction
		 *        with null env (zero-allocation .rodata cell in codegen). The real function's
		 *        signature is never modified.
		 * @param targetName Qualified or short name of the target function symbol.
		 * @param callableType The Callable (or compatible Function) type to materialize.
		 * @param sourceLocation Source location for diagnostics.
		 * @return Variable holding the closure cell pointer.
		 */
		MIRVariableIdentifier lowerFunctionSymbolToCallable( const std::string& targetName, const semantic::TypeSharedPointer& callableType, const lookup::SourceSharedPointer& sourceLocation );
		// Returns true when a bare identifier names a type, function, global
		// or module constant that can be resolved without a local binding.
		bool isResolvableIdentifierName( const std::string& identifierName );
		// Resolves a bare identifier that names an instance field of the
		// current class to its address (self.field), or INVALID when it
		// does not name a field.
		MIRVariableIdentifier lowerImplicitFieldAddress( const std::string& fieldName, const semantic::TypeSharedPointer& fieldType, const lookup::SourceSharedPointer& sourceLocation );
		// Registers every top-level name of the HIR module so identifiers that
		// reference not-yet-lowered declarations are still recognized.
		void collectResolvableNames( hir::HIRModule& hirModule );
		// Registers a function (and its nested functions) by name and owner.
		void collectFunctionNames( const std::shared_ptr<hir::HIRFunctionDefinition>& functionDefinition );
		// Names declared anywhere in the HIR module.
		std::unordered_set<std::string> resolvableNames;
		MIRVariableIdentifier lowerBinaryOperation( hir::HIRBinaryOperation& hirBinaryOp );
		// Byte size used to scale pointer arithmetic for the given element type.
		int typeSizeInBytes( const semantic::TypeSharedPointer& type );
		// Short-circuiting lowering for logical and/or.
		MIRVariableIdentifier lowerLogicalOperation( hir::HIRBinaryOperation& hirBinaryOp );
		// Normalize any value to a proper boolean (double negation).
		MIRVariableIdentifier normalizeBooleanValue( MIRVariableIdentifier valueVariable );
		MIRVariableIdentifier lowerUnaryOperation( hir::HIRUnaryOperation& hirUnaryOp );
		MIRVariableIdentifier lowerFunctionCall( hir::HIRFunctionCall& hirCall );
		// Walks the ancestor chain to find the nearest class declaring a
		// constructor of the given arity for a parent(...) call.
		std::string resolveParentConstructorName( const std::string& parentClassName, size_t argumentCount );
		MIRVariableIdentifier lowerMethodCall( hir::HIRMethodCall& hirMethodCall );
		/**
		 * @brief Resolves the generator function base name for a method-call
		 *        iterable expression such as `for x in obj.gen(...)`.
		 *
		 * The base name is the owner class qualified name plus the method
		 * name (for example `pkg.Class.method`), matching the LLVM function
		 * name used for generator functions declared inside a class.
		 *
		 * @param methodCall The method-call HIR node (receiver plus method name).
		 * @return The generator function base name, or an empty string when
		 *         the receiver type cannot be resolved.
		 */
		std::string resolveMethodGeneratorBaseName( hir::HIRMethodCall& methodCall );
		MIRVariableIdentifier lowerFieldAccess( hir::HIRFieldAccess& hirFieldAccess );
		MIRVariableIdentifier lowerIndexAccess( hir::HIRIndexAccess& hirIndexAccess );
		MIRVariableIdentifier lowerConstruct( hir::HIRConstruct& hirConstruct );
		
		// Instruction emission
		MIRVariableIdentifier emitInstruction( MIRInstruction instruction );
		void emitTerminator( MIRInstruction terminator );
		void switchToBlock( std::shared_ptr<MIRBasicBlock> targetBlock );
		void ensureBlockTerminated();
		
		// Loop context for break/continue
		struct LoopContext {
			MIRBlockIdentifier headerBlockIdentifier;
			MIRBlockIdentifier exitBlockIdentifier;
			MIRBlockIdentifier updateBlockIdentifier;
			size_t deferCountAtEntry = 0;
		};
		
		// State
		std::shared_ptr<MIRModuleDefinition> currentModule;
		std::shared_ptr<MIRFunctionDefinition> currentFunction;
		std::shared_ptr<MIRBasicBlock> currentBlock;
		std::stack<LoopContext> loopContextStack;
		MIRInstructionIdentifier nextInstructionIdentifier = 0;
		std::string currentClassName;
		std::string currentParentClassName;
		
		// Maps variable names to their MIR variable identifiers within current function
		std::unordered_map<std::string, MIRVariableIdentifier> variableNameMap;
		
		// Lambda counter for generating unique names
		unsigned int lambdaCounter = 0;
		
		// Captured variable names per nested function (populated by lowerNestedFunction)
		std::unordered_map<std::string, std::vector<std::string>> nestedFunctionCaptures;
		
		// Free variable collection for nested functions and lambdas
		void collectFreeVariables(
			const hir::HIRNodeSharedPointer& node,
			const std::unordered_set<std::string>& boundNames,
			std::vector<std::string>& capturedNames,
			std::unordered_set<std::string>& seenCaptures );
		
		// Deferred statements accumulated during function lowering (emitted LIFO before returns)
		std::vector<hir::HIRNodeSharedPointer> deferredStatements;
		
		void emitDeferredStatements();
		
		// Active landing pad for try/catch — when set, calls emit InvokeFunction instead of CallFunction
		MIRBlockIdentifier activeLandingPad = INVALID_BLOCK_IDENTIFIER;
		
		// Cleanup entries for try constructs that have a finally body.
		std::deque<MIRCleanupEntry> cleanupStack;
		
		// Counter used to generate unique cleanup state slot names.
		unsigned int cleanupCounter = 0;
		
		// Returns true when any active cleanup entry is nested inside the
		// loop at targetLoopDepth (so break/continue must run its finally).
		bool hasCleanupInsideLoop( size_t targetLoopDepth );
		
		// Pushes a cleanup entry for a try construct with a finally body,
		// allocating the pending action/exception/return state slots.
		MIRCleanupEntry* pushCleanupEntry( const std::shared_ptr<MIRBasicBlock>& finallyBlock );
		
		// Initializes the pending action to Normal and the exception/return
		// slots to null/zero constants.
		void initializeCleanupEntryState( MIRCleanupEntry& entry );
		
		// Stores the pending action code into the entry's action slot.
		void setCleanupActionValue( MIRCleanupEntry& entry, int64_t actionValue );
		
		// Stores a pending return value into the entry's return slot.
		void setCleanupEntryReturn( MIRCleanupEntry& entry, MIRVariableIdentifier returnValueVar );
		
		// Stores a pending unwind exception header into the entry's exception slot.
		void setCleanupEntryException( MIRCleanupEntry& entry, MIRVariableIdentifier exceptionVar );
		
		// Redirects an abrupt exit (return/break/continue) through the
		// cleanup entries that must run, recording pending payloads in the
		// entry state slots.
		void unwindCleanupForAbruptExit( int64_t actionValue, MIRVariableIdentifier pendingReturnValue, MIRBlockIdentifier pendingLoopTarget, size_t targetLoopDepth );
		
		// Propagates a finally exit action to enclosing cleanup entries.
		void propagateCleanupExitThroughCleanups( int64_t actionValue, MIRVariableIdentifier pendingReturnValue, MIRBlockIdentifier pendingLoopTarget );
		
		// Emits the finally block exit dispatch, reading the pending action
		// from its state slot.
		void emitFinallyExitDispatch( const MIRCleanupEntry& entry, std::shared_ptr<MIRBasicBlock> mergeBlock );
		
		// Emits the loop exit continuation of a finally exit dispatch,
		// propagating to enclosing cleanups when they are inside the loop.
		void emitLoopCleanupDispatch( const MIRCleanupEntry& entry );
		
		// Generic class type substitutions: className -> (paramName -> concreteTypeName)
		std::unordered_map<std::string, std::unordered_map<std::string, std::string>> genericClassSubstitutions;
		
		const semantic::Registry* typeRegistry;
		diagnostic::Engine& diagnosticEngine;
	
	};

} // namespace uranite::ir::mir

#endif // end _URANITE_IR_MIR_LOWERING_HPP_
