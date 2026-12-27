
//
// @author hxAri (hxari)
// @create 13-06-2026
// @github https://github.com/uranite-lang/uranite
//
// Uranite Copyright (c) 2025 - hxAri <hxari@proton.me>
// Uranite Licence under GNU General Public Licence v3
//

#ifndef _URANITE_IR_MIR_CODEGEN_HPP_
#define _URANITE_IR_MIR_CODEGEN_HPP_

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>
#include <llvm/IR/Verifier.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>

#include "uranite/codegen/default-runtime.hpp"
#include "uranite/descriptor/descriptor.hpp"
#include "uranite/diagnostic/diagnostic.hpp"
#include "uranite/ir/mir.hpp"
#include "uranite/semantic/analyzer.hpp"

namespace uranite::ir::mir {
	
	/**
	 * @brief Calling convention kind selected from the LLVM target triple.
	 *
	 * `SysVAMD64` is the x86-64 System V AMD64 ABI. `AAPCS64` is the ARM64
	 * Procedure Call Standard (AArch64 PCS). `Unsupported` covers every other
	 * architecture: C-ABI struct boundaries there must produce a compiler
	 * diagnostic instead of silently reusing SysV AMD64 eightbyte rules.
	 */
	enum class TargetAbiKind {
		SysVAMD64,
		AAPCS64,
		Unsupported
	};
	
	/** @brief Generates LLVM IR from the MIR control-flow graph representation. */
	class MIRCodegen {
	public:
		
		MIRCodegen( semantic::Analyzer& semanticAnalyzer, diagnostic::Engine& diagnosticEngine );
		
		/** @brief Overrides the target triple for cross-compilation. */
		void setTargetTriple( const std::string& triple );
		
		/** @brief Generates LLVM IR for all functions in the MIR module. */
		bool generate( MIRModuleDefinition& mirModule );
		
		/** @brief Returns the generated LLVM module. */
		llvm::Module* getModule();
		
		/** @brief Writes generated IR to a text file. */
		bool writeIR( const std::string& filename );
		
		/** @brief Writes generated IR to an object file. */
		bool writeObject( const std::string& filename );
		
		/**
		 * @brief Selects the C-ABI kind for a target triple string.
		 *
		 * `x86_64` triples map to `SysVAMD64`; `aarch64`/`arm64` triples map
		 * to `AAPCS64`; every other architecture maps to `Unsupported`.
		 *
		 * @param triple LLVM target triple (for example `aarch64-linux-gnu`).
		 * @return The ABI kind governing C struct boundaries for that triple.
		 */
		static TargetAbiKind targetAbiKindForTriple( const std::string& triple );
		
		/** @brief Returns the ABI kind selected by the current target triple. */
		TargetAbiKind getTargetAbiKind() const;
		
		/** @brief Remaining general-purpose registers in the current call plan. */
		int getRemainingGpRegisters() const;
		
		/** @brief Remaining SSE / SIMD-FP registers in the current call plan. */
		int getRemainingSseRegisters() const;
		
		/**
		 * @brief Classifies a C struct for the selected target ABI.
		 *
		 * On `SysVAMD64` this recursively flattens true nested LLVM struct
		 * types (for example `{ { float, float }, double }`) so each
		 * eightbyte is classified from its innermost scalar fields. On
		 * `AAPCS64` homogeneous floating-point aggregates classify to a
		 * single `[N x float]`/`[N x double]` array type and other small
		 * composites classify to `i64`/`[2 x i64]` register chunks. On
		 * `Unsupported` targets this reports a compiler diagnostic and
		 * returns no register classification.
		 *
		 * @param structType LLVM struct type with the exact C layout.
		 * @return Register types for the struct, or empty when the struct must be passed indirectly.
		 */
		std::vector<llvm::Type*> classifyCAbiStruct( llvm::StructType* structType );
		
		/** @brief SysV AMD64 lowering plan for one C ABI parameter. */
		struct CAbiParameterPlan {
			/** @brief LLVM parameter types contributed by this argument. */
			std::vector<llvm::Type*> abiTypes;
			/** @brief Flattened eightbytes / register chunks when passed in registers. */
			std::vector<llvm::Type*> eightbytes;
			/** @brief Struct type passed indirectly byval (SysV AMD64 only), or nullptr. */
			llvm::StructType* byvalType = nullptr;
			/** @brief Original struct type when this argument is a C struct. */
			llvm::StructType* originalStructType = nullptr;
			/** @brief True for an AAPCS64 homogeneous floating-point aggregate. */
			bool isHomogeneousFloatingAggregate = false;
			/** @brief Homogeneous element count for an HFA argument. */
			size_t homogeneousElementCount = 0;
			/** @brief Homogeneous element type (`float` or `double`) for an HFA argument. */
			llvm::Type* homogeneousElementType = nullptr;
			/** @brief True when AAPCS64 passes a private copy by reference (>16B non-HFA). */
			bool passedByReferenceCopy = false;
			/** @brief True when the whole argument spills to the stack (AAPCS64). */
			bool spilledToStack = false;
		};
		/** @brief SysV AMD64 / AAPCS64 lowering plan for a C ABI return value. */
		struct CAbiReturnPlan {
			/** @brief LLVM return type (coerced eightbyte, struct, void for sret, or native). */
			llvm::Type* returnType = nullptr;
			/** @brief Hidden sret struct type, or nullptr when returned in registers. */
			llvm::StructType* sretType = nullptr;
			/** @brief Original struct type when the return value is a struct. */
			llvm::StructType* originalStructType = nullptr;
			/** @brief Flattened eightbytes / register chunks for a register return. */
			std::vector<llvm::Type*> eightbytes;
			/** @brief True for an AAPCS64 homogeneous floating-point aggregate. */
			bool isHomogeneousFloatingAggregate = false;
			/** @brief Homogeneous element count for an HFA return. */
			size_t homogeneousElementCount = 0;
			/** @brief Homogeneous element type (`float` or `double`) for an HFA return. */
			llvm::Type* homogeneousElementType = nullptr;
		};
		/** @brief Resets per-call ABI register accounting and deferred attributes. */
		void resetCAbiRegisterState( bool hasSret );
		/** @brief Plans one C ABI parameter, consuming its ABI registers. */
		CAbiParameterPlan planCAbiParameter( semantic::TypeSharedPointer parameterType );
		/** @brief Plans a C ABI return value (register chunks or sret). */
		CAbiReturnPlan planCAbiReturn( semantic::TypeSharedPointer returnType );
	
	private:
		
		void generateFunction( MIRFunctionDefinition& functionDefinition );
		void generateBasicBlock( MIRBasicBlock& basicBlock, MIRFunctionDefinition& functionDefinition );
		void generateInstruction( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		
		// Instruction category generators
		void generateAllocateLocal( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		void generateLoadVariable( const MIRInstruction& instruction );
		void generateStoreVariable( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		void generateCopyValue( const MIRInstruction& instruction );
		void generateMoveValue( const MIRInstruction& instruction );
		void generateConstantInteger( const MIRInstruction& instruction );
		void generateConstantFloat( const MIRInstruction& instruction );
		void generateConstantBoolean( const MIRInstruction& instruction );
		void generateConstantString( const MIRInstruction& instruction );
		void generateConstantChar( const MIRInstruction& instruction );
		void generateConstantNone( const MIRInstruction& instruction );
		void generateLoadMetadataField( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		void generateArithmetic( const MIRInstruction& instruction );
		void generateComparison( const MIRInstruction& instruction );
		void generateLogical( const MIRInstruction& instruction );
		void generateBitwise( const MIRInstruction& instruction );
		void generateCastType( const MIRInstruction& instruction );
		void generateCallFunction( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		/**
		 * @brief Appends one call argument lowered to the target C ABI.
		 *
		 * Struct arguments are flattened into SysV AMD64 eightbyte values
		 * (INTEGER/SSE) at the C boundary; every other type keeps its normal
		 * Uranite representation.
		 *
		 * @param parameterType Declared parameter type at the call boundary.
		 * @param argumentValue Raw LLVM value produced by Uranite lowering.
		 * @param paramTypes Receives the LLVM parameter types for this argument.
		 * @param arguments Receives the LLVM argument values for this argument.
		 */
		void appendCAbiArgument( semantic::TypeSharedPointer parameterType, llvm::Value* argumentValue, std::vector<llvm::Type*>& paramTypes, std::vector<llvm::Value*>& arguments );
		/**
		 * @brief Allocates distinct heap storage for one dynamic C-ABI struct value.
		 *
		 * Mirrors ConstructObject, which heap-allocates every newly constructed
		 * Uranite struct, so a struct value produced inside a loop keeps its own
		 * storage on every execution instead of aliasing a shared entry-block
		 * alloca. The allocation is exactly the type's allocation size, in
		 * either the current basic block (never an unbounded loop-body alloca).
		 *
		 * @param structType LLVM struct type to allocate.
		 * @param name Base name for the malloc result.
		 * @return Heap pointer written by, or holding, this dynamic struct value.
		 */
		llvm::Value* allocateHeapStructStorage( llvm::Type* structType, const std::string& name );
		/** @brief AAPCS64 homogeneous floating-point aggregate classification. */
		struct HomogeneousFloatingAggregateInfo {
			/** @brief True when the struct is a single-element-kind float/double HFA. */
			bool isHfa = false;
			/** @brief Shared leaf element type (`float` or `double`). */
			llvm::Type* elementType = nullptr;
			/** @brief Number of homogeneous leaf elements (1..4 for an HFA). */
			size_t elementCount = 0;
		};
		/** @brief Detects an AAPCS64 HFA by recursively flattening nested structs. */
		HomogeneousFloatingAggregateInfo classifyHomogeneousFloatingAggregate( llvm::StructType* structType );
		/** @brief Classifies a C struct into AAPCS64 register types (empty when passed indirectly). */
		std::vector<llvm::Type*> classifyCAbiStructAAPCS64( llvm::StructType* structType );
		/** @brief Plans one C ABI parameter under AAPCS64, consuming x0-x7 / v0-v7 registers. */
		CAbiParameterPlan planCAbiParameterAAPCS64( semantic::TypeSharedPointer parameterType );
		/**
		 * @brief Reports that a C-ABI struct boundary has no supported ABI.
		 *
		 * Emitted at most once per codegen instance; generation then fails
		 * instead of silently applying SysV AMD64 rules to the target.
		 *
		 * @param structType Struct crossing the boundary, or nullptr when unknown.
		 */
		void reportUnsupportedCAbiStructBoundary( llvm::StructType* structType );
		/** @brief Argument indexes that need byval attributes on the next C call. */
		std::vector<size_t> pendingByvalIndexes;
		/** @brief Struct types matching pendingByvalIndexes. */
		std::vector<llvm::StructType*> pendingByvalTypes;
		/** @brief Remaining SysV AMD64 general-purpose registers for the current call. */
		int remainingGpRegisters = 6;
		/** @brief Remaining SysV AMD64 SSE / AAPCS64 SIMD-FP registers for the current call. */
		int remainingSseRegisters = 8;
		/** @brief ABI kind selected from the current target triple (SysV AMD64 until generate()). */
		TargetAbiKind currentTargetAbiKind = TargetAbiKind::SysVAMD64;
		/** @brief True once an unsupported-target struct boundary diagnostic was emitted. */
		bool unsupportedCAbiBoundaryReported = false;
		/** @brief True when any struct boundary was seen on an unsupported target. */
		bool unsupportedCAbiBoundarySeen = false;
		/** @brief Semantic C signatures of declared extern functions keyed by their LLVM function. */
		std::unordered_map<llvm::Function*, MIRExternFunction> externFunctionSignatures;
		llvm::Value* emitCallOrInvoke( const MIRInstruction& instruction, llvm::Function* callee, std::vector<llvm::Value*>& arguments );
		llvm::Value* emitIndirectCallOrInvoke( const MIRInstruction& instruction, llvm::FunctionType* calleeType, llvm::Value* calleePointer, std::vector<llvm::Value*>& arguments );
		llvm::Value* reinterpretErasedPrimitiveResult( const MIRInstruction& instruction, llvm::Value* callResult );
		void generateReturnValue( const MIRInstruction& instruction );
		void generateBranchConditional( const MIRInstruction& instruction );
		void generateJumpUnconditional( const MIRInstruction& instruction );
		void generateSwitchBranch( const MIRInstruction& instruction );
		void generateComputeFieldAddress( const MIRInstruction& instruction );
		void generateComputeIndexAddress( const MIRInstruction& instruction );
		void generateHeapAllocate( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		void generateHeapFree( const MIRInstruction& instruction );
		/**
		 * @brief Dormant (Batch 1) MakeClosure codegen: builds a 16-byte { ptr fnPtr, ptr envPtr }
		 *        closure cell. Null/absent env with a constant thunk emits a zero-allocation
		 *        internal constant cell; otherwise allocates via getOrCreateMalloc() and stores
		 *        fnPtr at offset 0 and envPtr at offset 8. No producer emits MakeClosure yet.
		 */
		void generateMakeClosure( const MIRInstruction& instruction );
		/**
		 * @brief Dormant (Batch 1) null-Callable trap helper for Batch 2 invocation.
		 *        Branches from the current block to a new cold block that writes a private
		 *        diagnostic to stderr (write(2, msg, len)), calls abort(), then unreachable.
		 *        Declares write/abort lazily so modules that never invoke a Callable gain no
		 *        extra external declarations. Caller must set a fresh insert block afterwards.
		 */
		void emitNullCallableTrap( llvm::BasicBlock* trapBlock = nullptr );
		void emitDropCallForVariable( MIRVariableIdentifier variableId, llvm::Value* pointer );
		void emitDroperScopeCleanup( MIRVariableIdentifier excludeVariable );
		void registerDroperCleanupEntry( MIRVariableIdentifier variableId, const std::string& typeName );
 		bool isOptionalBoxedInnerType( const semantic::TypeSharedPointer& innerType );
 		bool optionalInnerIsScalarKind( const semantic::TypeSharedPointer& innerType );
 		llvm::Type* optionalScalarLLVMType( const semantic::TypeSharedPointer& innerType );
 		llvm::StructType* getOrCreateUnionLLVMType();
 		bool isUnionType( const semantic::TypeSharedPointer& semanticType ) const;
 		int32_t getUnionVariantTag( const semantic::TypeSharedPointer& unionType, const semantic::TypeSharedPointer& valueType ) const;
 		llvm::Value* packUnionValue( llvm::Value* rawValue, const semantic::TypeSharedPointer& rawType, const semantic::TypeSharedPointer& unionType, MIRFunctionDefinition& functionDefinition );
		llvm::Value* remapUnionValue( llvm::Value* unionValue, const semantic::TypeSharedPointer& sourceUnionType, const semantic::TypeSharedPointer& targetUnionType, MIRFunctionDefinition& functionDefinition );
 		llvm::Value* unpackUnionValue( llvm::Value* unionValue, const semantic::TypeSharedPointer& unionType, const semantic::TypeSharedPointer& targetType, MIRFunctionDefinition& functionDefinition );
 		llvm::Value* createOptionalBox( llvm::Value* rawValue );
		llvm::Value* unwrapOptionalOperand( MIRVariableIdentifier operandId, MIRFunctionDefinition& functionDefinition );
		void emitOwnedBoxRelease( MIRVariableIdentifier variableId, MIRFunctionDefinition& functionDefinition );
		void generatePhiNode( const MIRInstruction& instruction );
		void generateConstructObject( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		void generateYield( const MIRInstruction& instruction );
		void generateGeneratorFunction( MIRFunctionDefinition& functionDefinition, const std::string& llvmFunctionName, llvm::Function* llvmFunction );
		void generateAsyncFunction( MIRFunctionDefinition& functionDefinition, const std::string& llvmFunctionName, llvm::Function* llvmFunction );
		
		// Helpers
		llvm::Type* toLLVMType( const semantic::TypeSharedPointer& semanticType );
		llvm::Type* resolveReturnType( const semantic::TypeSharedPointer& returnTypeDescriptor );
		bool functionReturnsConstructedObject( MIRFunctionDefinition& functionDefinition );
		llvm::Value* getVariableValue( MIRVariableIdentifier variableIdentifier );
		llvm::Value* loadVariableValue( MIRVariableIdentifier variableIdentifier );
		void setVariableValue( MIRVariableIdentifier variableIdentifier, llvm::Value* value );
		llvm::AllocaInst* createEntryBlockAllocation( llvm::Function* function, const std::string& name, llvm::Type* type );
		llvm::Function* getOrCreateMalloc();
		llvm::Function* getOrCreateCalloc();
		llvm::Function* getOrCreateFree();
		int getVtableFieldIndex( const std::string& typeName );
		
		/**
		 * @brief Generates a runtime throw of a newly constructed arithmetic error (e.g. ZeroDivisionError).
		 * @param errorClassName The qualified name of the error class to construct and throw.
		 * @param message The human-readable error message.
		 * @param source The source location for traceback injection.
		 * @param landingPadTarget The enclosing landing pad block identifier, or INVALID if none.
		 */
		void generateMIRThrowError( const std::string& errorClassName, const std::string& message, const lookup::SourceSharedPointer& source, MIRBlockIdentifier landingPadTarget = INVALID_BLOCK_IDENTIFIER );
		
		/**
		 * @brief Resolves or creates the per-class typeid global used for runtime instanceof checks.
		 * @param typeName Any known spelling of the class name (short, qualified, or generic); the
		 *        name is normalized (generic arguments stripped, package-relative fallback) so that
		 *        construction sites and instanceof checks converge on the same global. Classes with
		 *        an existing master vtable or itable marker reuse that global as their identity.
		 * @return The typeid global variable, or nullptr when the name is empty.
		 */
		llvm::GlobalVariable* getOrCreateClassTypeId( const std::string& typeName );
		
		/**
		 * @brief Lazily creates the zero-filled sentinel global used to null-guard instanceof loads.
		 * @return An 8-byte zero-initialized global whose address can be safely dereferenced as a
		 *         substitute object pointer when the real receiver is null (its first slot reads as
		 *         null, matching no typeid).
		 */
		llvm::GlobalVariable* getOrCreateInstanceofNullSentinel();
		
		/**
		 * @brief Collects the typeid globals of every concrete class that satisfies an instanceof target.
		 * @param targetType The semantic type being tested against (class or interface).
		 * @return Typeid globals for the target class itself plus every transitive subclass (for
		 *         class targets), or every class implementing the interface (for interface targets).
		 */
		std::vector<llvm::GlobalVariable*> collectInstanceofCandidates( const semantic::TypeSharedPointer& targetType );
		
		/**
		 * @brief Resolves or creates the runtime helper that tests whether a caught exception's
		 *        type name matches any of the supplied candidate names (subtypes included).
		 * @return The external function declaration, or nullptr on failure.
		 */
		llvm::Function* getOrCreateExceptionMatchesAny();
		
		/**
		 * @brief Resolves or creates the runtime helper that re-raises a caught exception wrapper
		 *        after no handler matches, preserving its original type name.
		 * @return The external function declaration, or nullptr on failure.
		 */
		llvm::Function* getOrCreateUraniteRethrow();
		// Collects every LLVM function that belongs to an overload set sharing
		// a base name (base, base#arity, and LLVM-uniquified base#arity.N).
		std::vector<llvm::Function*> collectOverloadCandidates( const std::string& baseName );
		// Selects the overload whose parameter types best match the given
		// types, returning nullptr when no candidate has the same arity.
		llvm::Function* selectOverloadByParameterTypes( const std::string& baseName, const std::vector<llvm::Type*>& parameterTypes );
		llvm::Function* getOrCreateUraniteReraise();
		
		llvm::Function* getOrCreateMemcpy();
		llvm::Function* getOrCreateStrlen();
		llvm::Function* getOrCreateStrcmp();
		llvm::Function* getOrCreateStringHash();
		llvm::Function* getOrCreateIntToBinStr();
		llvm::Function* getOrCreateStrCenter();
		llvm::Function* getOrCreateStrcpy();
		llvm::Function* getOrCreateStrcat();
		llvm::Function* getOrCreateStrstr();
		llvm::Function* getOrCreateStrncmp();
		llvm::Function* getOrCreateSnprintf();
		llvm::Function* getOrCreateWrite();
		llvm::Function* getOrCreateUraniteThrow();
		llvm::Function* getOrCreatePersonality();
		llvm::Function* getOrCreateBeginCatch();
		llvm::Function* getOrCreateExtern( const std::string& name, llvm::Type* returnType, std::vector<llvm::Type*> paramTypes );
		llvm::Type* resolveMemoryElementType( const semantic::TypeSharedPointer& operandType );
		bool isDeclaredNonNativeWrapperMethod( const MIRInstruction& instruction, const std::string& methodName ) const;
		bool tryBuiltinDescriptor( const std::string& typeName, const std::string& methodName, const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition );
		llvm::Function* getOrCreatePushFrame();
		llvm::Function* getOrCreatePopFrame();
		llvm::Function* getOrCreateSetFrameLocation();
		llvm::Function* getOrCreateGetFrameDepth();
		llvm::Function* getOrCreateGetFrameAt();
		llvm::Function* getOrCreateBuildTraceback();
		llvm::Function* getOrCreateRestoreFrames();
		llvm::Function* getOrCreateGetPushSerial();
		llvm::AllocaInst* getOrCreateTrySerialSlot( llvm::Function* enclosingFunction, llvm::BasicBlock* unwindDestination );
		bool registerCaughtThrowableBinding( MIRVariableIdentifier variableId, llvm::Value* caughtPointer );
		std::unordered_map<MIRVariableIdentifier, semantic::TypeSharedPointer> iteratorElementTypeByVar;
		semantic::TypeSharedPointer extractIteratorElementType( const std::string& concreteClassName );
		bool tryEmitSyntheticArrayListIteration( const MIRInstruction& instruction, MIRFunctionDefinition& functionDefinition, const std::string& methodName );
		int64_t resolveDroperItableSlot( const semantic::TypeSharedPointer& interfaceType );
		llvm::GlobalVariable* getOrCreateDroperGlobal( const std::string& globalName, llvm::Type* type, llvm::Constant* initialValue );
		void emitPushFrame( const std::string& file, int64_t line, int64_t column, const std::string& functionName );
		void emitUpdateFrameLocation( const lookup::SourceSharedPointer& sourceLocation );
		void emitPopFrame();
		
		semantic::Analyzer& semanticAnalyzer;
		diagnostic::Engine& diagnosticEngine;
		descriptor::Builtin builtinRegistry;
		std::shared_ptr<codegen::RuntimeInterface> runtimeInterface_;
		
		llvm::LLVMContext llvmContext;
		std::unique_ptr<llvm::Module> llvmModule;
		llvm::IRBuilder<> irBuilder;
		
		// Per-function mappings
		std::unordered_map<MIRVariableIdentifier, llvm::Value*> variableValueMap;
		std::unordered_map<MIRBlockIdentifier, llvm::BasicBlock*> blockMap;
		std::unordered_map<llvm::BasicBlock*, llvm::AllocaInst*> trySerialSlotMap;
		
		// Struct type cache
		std::unordered_map<std::string, llvm::StructType*> structTypeCache;
		
		// Function resolution: MIR name → LLVM function
		std::unordered_map<std::string, llvm::Function*> functionResolutionMap;
		
		// Cross-compilation target triple override (empty = host default)
		std::string targetTriple_;
		
		// Current module being generated (for type layout lookups)
		MIRModuleDefinition* currentMIRModule = nullptr;
		
		// Current function being generated (for variable descriptor lookups)
		MIRFunctionDefinition* currentMIRFunction = nullptr;
		
		// MIR function lookup for variadic parameter detection at call sites
		std::unordered_map<std::string, MIRFunctionDefinition*> mirFunctionDefinitionMap;
		
		// Names registered by extern declarations (take priority over Uranite functions)
		std::unordered_set<std::string> externDeclaredNames;
		
		// Tracks concrete class name for variables assigned via ConstructObject
		std::unordered_map<MIRVariableIdentifier, std::string> concreteClassMap;
		
		// Precomputed: functions that always return a construct of a specific class
		std::unordered_map<std::string, std::string> functionReturnConcreteClass;
		
		// Memory<T> element type per variable (compiler intrinsic tracking)
		std::unordered_map<MIRVariableIdentifier, llvm::Type*> memoryElementTypes;
		
		struct GeneratorContext {
			llvm::AllocaInst* stateVar = nullptr;
			llvm::AllocaInst* valueVar = nullptr;
			llvm::AllocaInst* doneVar = nullptr;
			llvm::BasicBlock* exitBlock = nullptr;
			llvm::StructType* structType = nullptr;
			llvm::Value* structPointer = nullptr;
			llvm::SwitchInst* dispatchSwitch = nullptr;
			int nextStateId = 1;
			std::string prefix;
			std::unordered_set<MIRVariableIdentifier> parameterVariables;
			std::unordered_map<std::string, llvm::GlobalVariable*> persistedLocals;
		};
		
		GeneratorContext* currentGeneratorContext = nullptr;
		bool isGeneratingAsyncWrapper = false;
		bool programHasAsyncFunctions = false;
		llvm::BasicBlock* asyncWrapperCatchBlock = nullptr;
		
		// Interface dispatch: class name → itable global variable
		std::unordered_map<std::string, llvm::GlobalVariable*> interfaceTableMap;
		
		// Runtime type identification: class name (base/short/qualified) → per-class typeid global
		std::unordered_map<std::string, llvm::GlobalVariable*> classTypeIdMap;
		
		// Null-object sentinel used to safely evaluate instanceof on potentially-null receivers
		llvm::GlobalVariable* instanceofNullSentinel = nullptr;
		
		// Interface dispatch: interface qualified name → ordered method names
		std::unordered_map<std::string, std::vector<std::string>> interfaceMethodOrder;
		
		// Master VTable: global interface index → slot offset in master vtable (1-based, 0 = class vtable)
		std::unordered_map<std::string, int> interfaceGlobalIndex;
		
		// Classes that have vtable pointers (implement interfaces)
		std::unordered_set<std::string> classesWithVtable;
		
		// Interfaces that have direct itable implementations (safe for vtable dispatch)
		std::unordered_set<std::string> interfacesWithDirectItable;
		
		// Abstract class dispatch: abstract class name → concrete subclass names
		std::unordered_map<std::string, std::vector<std::string>> abstractClassSubclasses;
		
		// Per-class vtable identifier constant (itable global or unique marker)
		std::unordered_map<std::string, llvm::Constant*> classVtableIdentifier;
		
		struct DroperCleanupEntry {
			MIRVariableIdentifier variableIdentifier;
			std::string qualifiedTypeName;
			llvm::AllocaInst* aliveFlag = nullptr;
			llvm::AllocaInst* pointerSlot = nullptr;
		};
		
		std::vector<DroperCleanupEntry> droperCleanupEntries;
		
		// Variables whose current value is a heap-boxed optional payload owned by this function
		std::unordered_set<MIRVariableIdentifier> optionalOwnedBoxes;
		
	};

} // namespace uranite::ir::mir

#endif // end _URANITE_IR_MIR_CODEGEN_HPP_
