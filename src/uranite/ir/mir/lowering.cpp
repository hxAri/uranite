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

#include <fmt/format.h>
#include <cctype>
#include <functional>
#include <set>

#include "uranite/ir/mir/lowering.hpp"
#include "uranite/semantic/qualnames.hpp"

namespace uranite::ir::mir {
	
	MIRLowering::MIRLowering( diagnostic::Engine& diagnosticEngine, const semantic::Registry* typeRegistry ) : 
	typeRegistry( typeRegistry ), 
	diagnosticEngine( diagnosticEngine ) {
	}
	
	std::shared_ptr<MIRModuleDefinition> MIRLowering::lower( hir::HIRModule& hirModule ) {
		this->currentModule = std::make_shared<MIRModuleDefinition>();
		this->currentModule->moduleName = hirModule.moduleName;
		this->collectResolvableNames( hirModule );
		if( this->typeRegistry != nullptr ) {
			for( const std::pair<const std::string, semantic::TypeSharedPointer>& registryEntry : this->typeRegistry->getUserTypes() ) {
				if( registryEntry.second == nullptr || registryEntry.second->kind != semantic::Type::Kind::Class ) {
					continue;
				}
				semantic::ClassType* classType = static_cast<semantic::ClassType*>( registryEntry.second.get() );
				if( classType->typeSubstitutions.empty() ) {
					continue;
				}
				std::string baseName = registryEntry.first;
				size_t bracketPosition = baseName.find( '<' );
				if( bracketPosition == std::string::npos ) {
					continue;
				}
				baseName = baseName.substr( 0, bracketPosition );
				std::unordered_map<std::string, std::string>& substitutions = this->genericClassSubstitutions[baseName];
				for( const std::pair<const std::string, semantic::TypeSharedPointer>& substitution : classType->typeSubstitutions ) {
					std::string concreteTypeName = substitution.second->name;
					size_t genericBracket = concreteTypeName.find( '<' );
					if( genericBracket != std::string::npos ) {
						concreteTypeName = concreteTypeName.substr( 0, genericBracket );
					}
					bool isConcreteType = ( substitution.second->kind != semantic::Type::Kind::GenericParameter );
					if( substitutions.count( substitution.first ) == 0 || isConcreteType ) {
						substitutions[substitution.first] = concreteTypeName;
					}
				}
			}
			
			// Transitively resolve substitutions: E -> K -> String becomes E -> String
			bool changed = true;
			int maxIterations = 10;
			while( changed && maxIterations-- > 0 ) {
				changed = false;
				for( std::pair<const std::string, std::unordered_map<std::string, std::string>>& classEntry : this->genericClassSubstitutions ) {
					for( std::pair<const std::string, std::string>& paramEntry : classEntry.second ) {
						for( const std::pair<const std::string, std::unordered_map<std::string, std::string>>& otherClass : this->genericClassSubstitutions ) {
							std::unordered_map<std::string, std::string>::const_iterator resolvedIt = otherClass.second.find( paramEntry.second );
							if( resolvedIt != otherClass.second.end() && resolvedIt->second != paramEntry.second ) {
								paramEntry.second = resolvedIt->second;
								changed = true;
							}
						}
					}
				}
			}
		}
		for( std::shared_ptr<hir::HIRClassDefinition>& classDefinition : hirModule.classDefinitions ) {
			if( classDefinition == nullptr ) {
				continue;
			}
			TypeLayoutDescriptor typeLayout;
			std::string layoutKeyName = classDefinition->classQualifiedName.empty() == false
				? classDefinition->classQualifiedName : classDefinition->className;
			typeLayout.typeQualifiedName = layoutKeyName;
			typeLayout.hasVirtualTable = true;
			if( typeLayout.hasVirtualTable == false && this->typeRegistry != nullptr ) {
				std::string shortName = classDefinition->className;
				size_t bracketPos = shortName.find( '<' );
				if( bracketPos != std::string::npos ) {
					shortName = shortName.substr( 0, bracketPos );
				}
				semantic::TypeSharedPointer semaType = this->typeRegistry->lookupType( shortName );
				if( semaType != nullptr && semaType->kind == semantic::Type::Kind::Class ) {
					semantic::ClassType* classTypePtr = static_cast<semantic::ClassType*>( semaType.get() );
					if( classTypePtr->isAbstract ||
						( classTypePtr->astDeclaration != nullptr && classTypePtr->astDeclaration->isAbstract ) ) {
						typeLayout.hasVirtualTable = true;
					}
					if( typeLayout.hasVirtualTable == false ) {
						semantic::TypeSharedPointer walkBase = classTypePtr->baseClass;
						while( walkBase != nullptr && walkBase->kind == semantic::Type::Kind::Class ) {
							semantic::ClassType* basePtr = static_cast<semantic::ClassType*>( walkBase.get() );
							if( basePtr->isAbstract ||
								( basePtr->astDeclaration != nullptr && basePtr->astDeclaration->isAbstract ) ) {
								typeLayout.hasVirtualTable = true;
								break;
							}
							walkBase = basePtr->baseClass;
						}
					}
				}
			}
			int fieldIndex = 0;
			if( typeLayout.hasVirtualTable ) {
				typeLayout.fieldByteOffsets.push_back( 0 );
				typeLayout.fieldNames.push_back( "__vtable" );
				typeLayout.fieldTypes.push_back( std::make_shared<semantic::Type>( semantic::Type::Kind::Pointer, "ptr" ) );
				fieldIndex++;
			}
			for( const hir::HIRFieldDescriptor& fieldDescriptor : classDefinition->fieldDescriptors ) {
				typeLayout.fieldByteOffsets.push_back( fieldIndex * 8 );
				typeLayout.fieldNames.push_back( fieldDescriptor.fieldName );
				typeLayout.fieldTypes.push_back( fieldDescriptor.fieldType );
				fieldIndex++;
			}
			typeLayout.typeSizeInBytes = fieldIndex * 8;
			typeLayout.typeAlignmentInBytes = 8;
			this->currentModule->typeLayoutTable[layoutKeyName] = typeLayout;
			if( layoutKeyName != classDefinition->className ) {
				this->currentModule->typeLayoutTable[classDefinition->className] = typeLayout;
			}
		}
		for( std::shared_ptr<hir::HIRStructDefinition>& structDefinition : hirModule.structDefinitions ) {
			if( structDefinition != nullptr ) {
				this->lowerStructDefinition( *structDefinition );
			}
		}
		for( std::shared_ptr<hir::HIRClassDefinition>& classDefinition : hirModule.classDefinitions ) {
			if( classDefinition == nullptr || classDefinition->parentClassQualifiedName.empty() ) {
				continue;
			}
			std::string parentName = classDefinition->parentClassQualifiedName;
			if( this->currentModule->typeLayoutTable.count( parentName ) == 0 ) {
				continue;
			}
			std::string childLayoutKey = classDefinition->classQualifiedName.empty() == false
				? classDefinition->classQualifiedName : classDefinition->className;
			TypeLayoutDescriptor& childLayout = this->currentModule->typeLayoutTable[childLayoutKey];
			const TypeLayoutDescriptor& parentLayout = this->currentModule->typeLayoutTable[parentName];
			std::vector<int> mergedOffsets;
			std::vector<std::string> mergedNames;
			std::vector<semantic::TypeSharedPointer> mergedTypes;
			int fieldIndex = 0;
			for( size_t parentFieldIndex = 0; parentFieldIndex < parentLayout.fieldNames.size(); parentFieldIndex++ ) {
				mergedOffsets.push_back( fieldIndex * 8 );
				mergedNames.push_back( parentLayout.fieldNames[parentFieldIndex] );
				mergedTypes.push_back( parentLayout.fieldTypes[parentFieldIndex] );
				fieldIndex++;
			}
			for( size_t ownFieldIndex = 0; ownFieldIndex < childLayout.fieldNames.size(); ownFieldIndex++ ) {
				if( childLayout.fieldNames[ownFieldIndex] == "__vtable" && parentLayout.hasVirtualTable ) {
					continue;
				}
				mergedOffsets.push_back( fieldIndex * 8 );
				mergedNames.push_back( childLayout.fieldNames[ownFieldIndex] );
				mergedTypes.push_back( childLayout.fieldTypes[ownFieldIndex] );
				fieldIndex++;
			}
			childLayout.fieldByteOffsets = std::move( mergedOffsets );
			childLayout.fieldNames = std::move( mergedNames );
			childLayout.fieldTypes = std::move( mergedTypes );
			childLayout.typeSizeInBytes = fieldIndex * 8;
			if( childLayoutKey != classDefinition->className ) {
				this->currentModule->typeLayoutTable[classDefinition->className] = childLayout;
			}
		}
		for( std::shared_ptr<hir::HIRConstantDefinition>& constantDefinition : hirModule.constantDefinitions ) {
			if( constantDefinition != nullptr && constantDefinition->initializerExpression != nullptr ) {
				MIRModuleConstant moduleConstant;
				hir::HIRNodeSharedPointer& initExpr = constantDefinition->initializerExpression;
				if( initExpr->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
					hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *initExpr );
					moduleConstant.kind = MIRModuleConstant::Integer;
					moduleConstant.integerValue = intLit.integerValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::FloatLiteral ) {
					hir::HIRFloatLiteral& floatLit = static_cast<hir::HIRFloatLiteral&>( *initExpr );
					moduleConstant.kind = MIRModuleConstant::Float;
					moduleConstant.floatValue = floatLit.floatValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::BooleanLiteral ) {
					hir::HIRBooleanLiteral& boolLit = static_cast<hir::HIRBooleanLiteral&>( *initExpr );
					moduleConstant.kind = MIRModuleConstant::Boolean;
					moduleConstant.booleanValue = boolLit.booleanValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::StringLiteral ) {
					hir::HIRStringLiteral& strLit = static_cast<hir::HIRStringLiteral&>( *initExpr );
					moduleConstant.kind = MIRModuleConstant::String;
					moduleConstant.stringValue = strLit.stringValue;
				}
				else {
					continue;
				}
				this->currentModule->moduleConstants[constantDefinition->constantName] = moduleConstant;
			}
		}
		for( std::shared_ptr<hir::HIREnumDefinition>& enumDefinition : hirModule.enumDefinitions ) {
			if( enumDefinition == nullptr ) {
				continue;
			}
			semantic::EnumTypeSharedPointer enumConstantType = nullptr;
			if( this->typeRegistry != nullptr ) {
				semantic::TypeSharedPointer enumLookup = this->typeRegistry->lookupType( enumDefinition->enumName );
				if( enumLookup != nullptr && enumLookup->kind == semantic::Type::Kind::Enum ) {
					enumConstantType = std::static_pointer_cast<semantic::EnumType>( enumLookup );
				}
			}
			for( size_t variantIndex = 0; variantIndex < enumDefinition->variantDescriptors.size(); variantIndex++ ) {
				hir::HIREnumVariantDescriptor& variant = enumDefinition->variantDescriptors[variantIndex];
				std::string constantKey = fmt::format( "{}.{}", enumDefinition->enumName, variant.variantName );
				MIRModuleConstant moduleConstant;
				moduleConstant.kind = MIRModuleConstant::Integer;
				semantic::EnumVariantInfo* semanticVariant = enumConstantType != nullptr
					? enumConstantType->findVariant( variant.variantName ) : nullptr;
				if( semanticVariant != nullptr ) {
					moduleConstant.integerValue = semanticVariant->discriminant;
				}
				else if( variant.backedValueExpression != nullptr &&
					variant.backedValueExpression->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
					hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *variant.backedValueExpression );
					moduleConstant.integerValue = intLit.integerValue;
				}
				else {
					moduleConstant.integerValue = static_cast<int64_t>( variantIndex );
				}
				this->currentModule->moduleConstants[constantKey] = moduleConstant;
			}
		}
		for( std::shared_ptr<hir::HIRGlobalVariableDefinition>& globalVarDefinition : hirModule.globalVariableDefinitions ) {
			if( globalVarDefinition == nullptr ) {
				continue;
			}
			MIRGlobalVariable mirGlobal;
			mirGlobal.variableName = globalVarDefinition->variableName;
			mirGlobal.variableType = globalVarDefinition->variableType;
			if( globalVarDefinition->initializerExpression != nullptr ) {
				hir::HIRNodeSharedPointer& initExpr = globalVarDefinition->initializerExpression;
				if( initExpr->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::Integer;
					mirGlobal.initialValue.integerValue = intLit.integerValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::FloatLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRFloatLiteral& floatLit = static_cast<hir::HIRFloatLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::Float;
					mirGlobal.initialValue.floatValue = floatLit.floatValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::BooleanLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRBooleanLiteral& boolLit = static_cast<hir::HIRBooleanLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::Boolean;
					mirGlobal.initialValue.booleanValue = boolLit.booleanValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::StringLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRStringLiteral& strLit = static_cast<hir::HIRStringLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::String;
					mirGlobal.initialValue.stringValue = strLit.stringValue;
				}
			}
			this->currentModule->globalVariables[globalVarDefinition->variableName] = mirGlobal;
			if( mirGlobal.hasInitializer == false && globalVarDefinition->initializerExpression != nullptr ) {
				std::string initializerFunctionName = fmt::format( "__global_init_{}", globalVarDefinition->variableName );
				for( char& character : initializerFunctionName ) {
					if( std::isalnum( static_cast<unsigned char>( character ) ) == 0 && character != '_' ) {
						character = '_';
					}
				}
				this->lowerGlobalInitializer(
					globalVarDefinition->variableName,
					initializerFunctionName,
					globalVarDefinition->initializerExpression
				);
				this->currentModule->globalVariables[globalVarDefinition->variableName].initializerFunctionName = initializerFunctionName;
				this->currentModule->globalInitializerOrder.push_back( initializerFunctionName );
			}
		}
		for( std::shared_ptr<hir::HIRExternFunctionDeclaration>& externDeclaration : hirModule.externFunctionDeclarations ) {
			if( externDeclaration == nullptr ) {
				continue;
			}
			MIRExternFunction mirExtern;
			mirExtern.functionName = externDeclaration->functionName;
			mirExtern.linkageName = externDeclaration->linkageName.empty() ?
				externDeclaration->functionName : externDeclaration->linkageName;
			mirExtern.returnType = externDeclaration->returnTypeDescriptor;
			mirExtern.isVariadic = externDeclaration->isVariadicFunction;
			for( hir::HIRParameterDescriptor& param : externDeclaration->parameterDescriptors ) {
				mirExtern.parameterTypes.push_back( param.parameterType );
			}
			this->currentModule->externFunctions.push_back( std::move( mirExtern ) );
		}
		for( std::shared_ptr<hir::HIRClassDefinition>& classDefinition : hirModule.classDefinitions ) {
			if( classDefinition != nullptr ) {
				this->lowerClassDefinition( *classDefinition );
			}
		}
		for( std::shared_ptr<hir::HIREnumDefinition>& enumDefinition : hirModule.enumDefinitions ) {
			if( enumDefinition == nullptr ) {
				continue;
			}
			this->lowerEnumMethodDefinitions( *enumDefinition );
		}
		for( std::shared_ptr<hir::HIRFunctionDefinition>& functionDefinition : hirModule.functionDefinitions ) {
			if( functionDefinition != nullptr ) {
				this->lowerFunctionDefinition( *functionDefinition );
			}
		}
		return this->currentModule;
	}
	
	void MIRLowering::lowerGlobalInitializer(
		const std::string& globalName,
		const std::string& functionName,
		const hir::HIRNodeSharedPointer& initializerExpression
	) {
		std::shared_ptr<MIRFunctionDefinition> initializerFunction = std::make_shared<MIRFunctionDefinition>();
		initializerFunction->functionName = functionName;
		initializerFunction->mangledFunctionName = functionName;
		initializerFunction->returnTypeDescriptor = std::make_shared<semantic::Type>(
			semantic::Type::Kind::Void, semantic::qualname::classes::Void::Name
		);
		std::shared_ptr<MIRFunctionDefinition> savedFunction = this->currentFunction;
		std::shared_ptr<MIRBasicBlock> savedBlock = this->currentBlock;
		std::unordered_map<std::string, MIRVariableIdentifier> savedVarMap = this->variableNameMap;
		std::string savedClassName = this->currentClassName;
		std::string savedParentClassName = this->currentParentClassName;
		MIRInstructionIdentifier savedNextInstr = this->nextInstructionIdentifier;
		std::vector<hir::HIRNodeSharedPointer> savedDeferred = this->deferredStatements;
		std::stack<LoopContext> savedLoopContexts = this->loopContextStack;
		this->currentFunction = initializerFunction;
		this->currentBlock = nullptr;
		this->nextInstructionIdentifier = 0;
		this->variableNameMap.clear();
		this->deferredStatements.clear();
		this->currentClassName = "";
		this->currentParentClassName = "";
		while( this->loopContextStack.empty() == false ) {
			this->loopContextStack.pop();
		}
		std::shared_ptr<MIRBasicBlock> entryBlock = initializerFunction->createBasicBlock( "entry" );
		this->switchToBlock( entryBlock );
		initializerFunction->entryBlockIdentifier = entryBlock->blockIdentifier;
		MIRVariableIdentifier initializedValue = this->lowerExpression( initializerExpression );
		MIRInstruction storeInstruction( MIRInstructionKind::StoreVariable );
		storeInstruction.sourceOperands.push_back( initializedValue );
		storeInstruction.calledFunctionQualifiedName = fmt::format( "@{}", globalName );
		this->emitInstruction( storeInstruction );
		MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
		this->emitInstruction( returnInstruction );
		this->currentFunction = savedFunction;
		this->currentBlock = savedBlock;
		this->variableNameMap = savedVarMap;
		this->currentClassName = savedClassName;
		this->currentParentClassName = savedParentClassName;
		this->nextInstructionIdentifier = savedNextInstr;
		this->deferredStatements = savedDeferred;
		this->loopContextStack = savedLoopContexts;
		this->currentModule->functionDefinitions.push_back( initializerFunction );
	}
	
	void MIRLowering::lowerFunctionDefinition( hir::HIRFunctionDefinition& hirFunction ) {
		std::shared_ptr<MIRFunctionDefinition> mirFunction = std::make_shared<MIRFunctionDefinition>();
		mirFunction->functionName = hirFunction.functionName;
		mirFunction->mangledFunctionName = hirFunction.mangledName;
		mirFunction->ownerClassQualifiedName = hirFunction.ownerClassName;
		mirFunction->returnTypeDescriptor = hirFunction.returnTypeDescriptor;
		mirFunction->sourceLocation = hirFunction.sourceLocation;
		mirFunction->isStaticMethod = hirFunction.isStaticMethod;
		mirFunction->isGeneratorFunction = hirFunction.isGeneratorFunction;
		mirFunction->isAsyncFunction = hirFunction.isAsyncFunction;
		mirFunction->isNakedFunction = hirFunction.isNakedMethod;
		if( hirFunction.isAsyncFunction && hirFunction.returnTypeDescriptor != nullptr ) {
			if( hirFunction.returnTypeDescriptor->kind == semantic::Type::Kind::Future ) {
				semantic::FutureType* futureType = static_cast<semantic::FutureType*>( hirFunction.returnTypeDescriptor.get() );
				mirFunction->asyncInnerReturnType = futureType->innerType;
			}
			else if( hirFunction.returnTypeDescriptor->kind == semantic::Type::Kind::Class ) {
				std::string typeName = hirFunction.returnTypeDescriptor->name;
				size_t openBracket = typeName.find( '<' );
				size_t closeBracket = typeName.rfind( '>' );
				if( openBracket != std::string::npos && closeBracket != std::string::npos ) {
					std::string elementName = typeName.substr( openBracket + 1, closeBracket - openBracket - 1 );
					mirFunction->asyncInnerReturnType = std::make_shared<semantic::Type>(
						semantic::Type::Kind::Class, elementName
					);
				}
			}
		}
		if( hirFunction.isGeneratorFunction && hirFunction.returnTypeDescriptor != nullptr ) {
			if( hirFunction.returnTypeDescriptor->kind == semantic::Type::Kind::Generator ) {
				semantic::GeneratorType* genType = static_cast<semantic::GeneratorType*>( hirFunction.returnTypeDescriptor.get() );
				mirFunction->generatorYieldType = genType->yieldType;
			}
			else if( hirFunction.returnTypeDescriptor->kind == semantic::Type::Kind::Class ) {
				std::string typeName = hirFunction.returnTypeDescriptor->name;
				size_t openBracket = typeName.find( '<' );
				size_t closeBracket = typeName.rfind( '>' );
				if( openBracket != std::string::npos && closeBracket != std::string::npos ) {
					std::string elementName = typeName.substr( openBracket + 1, closeBracket - openBracket - 1 );
					mirFunction->generatorYieldType = std::make_shared<semantic::Type>(
						semantic::Type::Kind::Class, elementName
					);
				}
			}
		}
		this->currentFunction = mirFunction;
		this->nextInstructionIdentifier = 0;
		this->variableNameMap.clear();
		this->deferredStatements.clear();
		this->cleanupStack.clear();
		
		std::shared_ptr<MIRBasicBlock> entryBlock = mirFunction->createBasicBlock( "entry" );
		this->switchToBlock( entryBlock );
		mirFunction->entryBlockIdentifier = entryBlock->blockIdentifier;
		
		for( size_t paramIndex = 0; paramIndex < hirFunction.parameterDescriptors.size(); paramIndex++ ) {
			const hir::HIRParameterDescriptor& parameterDescriptor = hirFunction.parameterDescriptors[paramIndex];
			MIRVariableIdentifier parameterVariable = mirFunction->allocateVariable(
				parameterDescriptor.parameterName,
				parameterDescriptor.parameterType,
				parameterDescriptor.isMutableParameter
			);
			mirFunction->variableDescriptorTable[parameterVariable].isParameterVariable = true;
			mirFunction->parameterVariableIdentifiers.push_back( parameterVariable );
			this->variableNameMap[parameterDescriptor.parameterName] = parameterVariable;
			if( parameterDescriptor.isVariadicParameter ) {
				mirFunction->variadicParameterIndex = static_cast<int>( paramIndex );
				if( parameterDescriptor.parameterType != nullptr ) {
					semantic::TypeSharedPointer elemType = parameterDescriptor.parameterType;
					if( elemType->kind == semantic::Type::Kind::Class ) {
						semantic::ClassType* classType = dynamic_cast<semantic::ClassType*>( elemType.get() );
						if( classType != nullptr && classType->typeSubstitutions.empty() == false ) {
							for( const std::pair<const std::string, semantic::TypeSharedPointer>& sub : classType->typeSubstitutions ) {
								if( sub.second != nullptr ) {
									mirFunction->variadicElementType = sub.second;
									break;
								}
							}
						}
					}
					if( mirFunction->variadicElementType == nullptr ) {
						if( elemType->kind == semantic::Type::Kind::Array ) {
							semantic::ArrayType* arrayType = dynamic_cast<semantic::ArrayType*>( elemType.get() );
							if( arrayType != nullptr && arrayType->elementType != nullptr ) {
								mirFunction->variadicElementType = arrayType->elementType;
							}
						}
					}
					if( mirFunction->variadicElementType == nullptr ) {
						std::string typeName = elemType->name;
						size_t openBracket = typeName.find( '<' );
						size_t closeBracket = typeName.rfind( '>' );
						if( openBracket != std::string::npos && closeBracket != std::string::npos ) {
							std::string elementName = typeName.substr( openBracket + 1, closeBracket - openBracket - 1 );
							mirFunction->variadicElementType = std::make_shared<semantic::Type>( semantic::Type::Kind::Class, elementName );
						}
						else if( elemType->kind != semantic::Type::Kind::Array ) {
							mirFunction->variadicElementType = elemType;
						}
					}
				}
			}
			if( parameterDescriptor.isKeywordParameter ) {
				mirFunction->keywordParameterIndex = static_cast<int>( paramIndex );
				if( parameterDescriptor.parameterType != nullptr ) {
					semantic::TypeSharedPointer kwType = parameterDescriptor.parameterType;
					if( kwType->kind == semantic::Type::Kind::Class ) {
						semantic::ClassType* classType = dynamic_cast<semantic::ClassType*>( kwType.get() );
						if( classType != nullptr && classType->typeSubstitutions.empty() == false ) {
							for( const std::pair<const std::string, semantic::TypeSharedPointer>& sub : classType->typeSubstitutions ) {
								if( sub.second != nullptr ) {
									mirFunction->keywordValueType = sub.second;
									break;
								}
							}
						}
					}
				}
			}
			if( parameterDescriptor.defaultValueExpression != nullptr ) {
				MIRModuleConstant defaultConstant;
				bool captured = false;
				switch( parameterDescriptor.defaultValueExpression->nodeKind ) {
					case hir::HIRNodeKind::StringLiteral: {
						hir::HIRStringLiteral& strLit = static_cast<hir::HIRStringLiteral&>( *parameterDescriptor.defaultValueExpression );
						defaultConstant.kind = MIRModuleConstant::String;
						defaultConstant.stringValue = strLit.stringValue;
						captured = true;
						break;
					}
					case hir::HIRNodeKind::IntegerLiteral: {
						hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *parameterDescriptor.defaultValueExpression );
						defaultConstant.kind = MIRModuleConstant::Integer;
						defaultConstant.integerValue = intLit.integerValue;
						captured = true;
						break;
					}
					case hir::HIRNodeKind::FloatLiteral: {
						hir::HIRFloatLiteral& floatLit = static_cast<hir::HIRFloatLiteral&>(
							*parameterDescriptor.defaultValueExpression );
						defaultConstant.kind = MIRModuleConstant::Float;
						defaultConstant.floatValue = floatLit.floatValue;
						captured = true;
						break;
					}
					case hir::HIRNodeKind::BooleanLiteral: {
						hir::HIRBooleanLiteral& boolLit = static_cast<hir::HIRBooleanLiteral&>( *parameterDescriptor.defaultValueExpression );
						defaultConstant.kind = MIRModuleConstant::Boolean;
						defaultConstant.booleanValue = boolLit.booleanValue;
						captured = true;
						break;
					}
					case hir::HIRNodeKind::NoneLiteral: {
						defaultConstant.kind = MIRModuleConstant::Null;
						captured = true;
						break;
					}
					case hir::HIRNodeKind::UnaryOperation: {
						hir::HIRUnaryOperation& unaryOp = static_cast<hir::HIRUnaryOperation&>( *parameterDescriptor.defaultValueExpression );
						if( unaryOp.operatorKind == token::Type::Minus && unaryOp.operandExpression != nullptr ) {
							if( unaryOp.operandExpression->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
								hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *unaryOp.operandExpression );
								defaultConstant.kind = MIRModuleConstant::Integer;
								defaultConstant.integerValue = -intLit.integerValue;
								captured = true;
							}
							else if( unaryOp.operandExpression->nodeKind == hir::HIRNodeKind::FloatLiteral ) {
								hir::HIRFloatLiteral& floatLit = static_cast<hir::HIRFloatLiteral&>( *unaryOp.operandExpression );
								defaultConstant.kind = MIRModuleConstant::Float;
								defaultConstant.floatValue = -floatLit.floatValue;
								captured = true;
							}
						}
						break;
					}
					default:
						break;
				}
				if( captured ) {
					mirFunction->parameterDefaultValues[static_cast<int>( paramIndex )] = defaultConstant;
				}
			}
		}
		
		// Constructor field promotion: constructor parameters declared with a
		// visibility modifier promote to instance fields. Assign each promoted
		// parameter value to its field before the constructor body runs.
		if( hirFunction.parameterDescriptors.empty() == false &&
			hirFunction.parameterDescriptors[0].isSelfParameter ) {
			std::string promotionOwnerShortName = mirFunction->ownerClassQualifiedName;
			size_t promotionOwnerDot = promotionOwnerShortName.rfind( '.' );
			if( promotionOwnerDot != std::string::npos ) {
				promotionOwnerShortName = promotionOwnerShortName.substr( promotionOwnerDot + 1 );
			}
			if( promotionOwnerShortName == hirFunction.functionName ) {
				std::unordered_map<std::string, MIRVariableIdentifier>::iterator promotionSelfLookup =
					this->variableNameMap.find( semantic::qualname::identifier::Self );
				if( promotionSelfLookup != this->variableNameMap.end() ) {
					for( const hir::HIRParameterDescriptor& promotionParameter : hirFunction.parameterDescriptors ) {
						if( promotionParameter.isSelfParameter || promotionParameter.isPropertyParameter == false ) {
							continue;
						}
						int promotionFieldIndex = -1;
						std::vector<std::string> promotionLayoutKeys;
						promotionLayoutKeys.push_back( mirFunction->ownerClassQualifiedName );
						promotionLayoutKeys.push_back( promotionOwnerShortName );
						for( const std::string& promotionLayoutKey : promotionLayoutKeys ) {
							std::string promotionLayoutName = promotionLayoutKey;
							size_t promotionGenericPosition = promotionLayoutName.find( '<' );
							if( promotionGenericPosition != std::string::npos ) {
								promotionLayoutName = promotionLayoutName.substr( 0, promotionGenericPosition );
							}
							std::unordered_map<std::string, TypeLayoutDescriptor>::iterator promotionLayoutLookup =
								this->currentModule->typeLayoutTable.find( promotionLayoutName );
							if( promotionLayoutLookup == this->currentModule->typeLayoutTable.end() ) {
								continue;
							}
							for( size_t promotionFieldPosition = 0;
								promotionFieldPosition < promotionLayoutLookup->second.fieldNames.size();
								promotionFieldPosition++ ) {
								if( promotionLayoutLookup->second.fieldNames[promotionFieldPosition] == promotionParameter.parameterName ) {
									promotionFieldIndex = static_cast<int>( promotionFieldPosition );
									break;
								}
							}
							if( promotionFieldIndex >= 0 ) {
								break;
							}
						}
						MIRInstruction promotionAddressInstruction( MIRInstructionKind::ComputeFieldAddress );
						promotionAddressInstruction.sourceOperands.push_back( promotionSelfLookup->second );
						promotionAddressInstruction.fieldAccessName = promotionParameter.parameterName;
						promotionAddressInstruction.fieldLayoutIndex = promotionFieldIndex;
						promotionAddressInstruction.operandType = promotionParameter.parameterType;
						promotionAddressInstruction.sourceLocation = hirFunction.sourceLocation;
						MIRVariableIdentifier promotionFieldAddress = mirFunction->allocateVariable( fmt::format( "_promoted_{}", promotionParameter.parameterName ), promotionParameter.parameterType, false );
						promotionAddressInstruction.destinationVariable = promotionFieldAddress;
						this->emitInstruction( promotionAddressInstruction );
						std::unordered_map<std::string, MIRVariableIdentifier>::iterator promotionValueLookup = this->variableNameMap.find( promotionParameter.parameterName );
						if( promotionValueLookup != this->variableNameMap.end() ) {
							MIRInstruction promotionStoreInstruction( MIRInstructionKind::StoreVariable );
							promotionStoreInstruction.destinationVariable = promotionFieldAddress;
							promotionStoreInstruction.sourceOperands.push_back( promotionValueLookup->second );
							promotionStoreInstruction.sourceLocation = hirFunction.sourceLocation;
							this->emitInstruction( promotionStoreInstruction );
						}
					}
				}
			}
		}
		if( hirFunction.functionBody != nullptr ) {
			this->lowerBlock( *hirFunction.functionBody );
		}
		for( std::shared_ptr<hir::HIRFunctionDefinition>& nestedFunc : hirFunction.nestedFunctionDefinitions ) {
			if( nestedFunc != nullptr ) {
				this->lowerNestedFunction( *nestedFunc );
			}
		}
		for( std::shared_ptr<MIRBasicBlock>& block : this->currentFunction->controlFlowBlocks ) {
			for( MIRInstruction& instr : block->blockInstructions ) {
				if( instr.instructionKind == MIRInstructionKind::CallFunction ||
					instr.instructionKind == MIRInstructionKind::InvokeFunction ) {
					std::unordered_map<std::string, std::vector<std::string>>::iterator captureIt = this->nestedFunctionCaptures.find( instr.calledFunctionQualifiedName );
					if( captureIt != this->nestedFunctionCaptures.end() ) {
						for( const std::string& captureName : captureIt->second ) {
							std::unordered_map<std::string, MIRVariableIdentifier>::iterator varIt = this->variableNameMap.find( captureName );
							if( varIt != this->variableNameMap.end() ) {
								instr.sourceOperands.push_back( varIt->second );
							}
						}
					}
				}
			}
		}
		this->ensureBlockTerminated();
		this->currentModule->functionDefinitions.push_back( std::move( mirFunction ) );
		this->currentFunction = nullptr;
		this->currentBlock = nullptr;
	}
	
	void MIRLowering::collectFreeVariables(
			const hir::HIRNodeSharedPointer& node,
			const std::unordered_set<std::string>& boundNames,
			std::vector<std::string>& capturedNames,
			std::unordered_set<std::string>& seenCaptures ) {
		if( node == nullptr ) {
			return;
		}
		switch( node->nodeKind ) {
			case hir::HIRNodeKind::Identifier: {
				hir::HIRIdentifier& ident = static_cast<hir::HIRIdentifier&>( *node );
				if( boundNames.count( ident.identifierName ) == 0 &&
					this->variableNameMap.count( ident.identifierName ) > 0 &&
					seenCaptures.count( ident.identifierName ) == 0 ) {
					capturedNames.push_back( ident.identifierName );
					seenCaptures.insert( ident.identifierName );
				}
				break;
			}
			case hir::HIRNodeKind::BinaryOperation: {
				hir::HIRBinaryOperation& binOp = static_cast<hir::HIRBinaryOperation&>( *node );
				this->collectFreeVariables( binOp.leftOperand, boundNames, capturedNames, seenCaptures );
				this->collectFreeVariables( binOp.rightOperand, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::UnaryOperation: {
				hir::HIRUnaryOperation& unOp = static_cast<hir::HIRUnaryOperation&>( *node );
				this->collectFreeVariables( unOp.operandExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::FunctionCall: {
				hir::HIRFunctionCall& call = static_cast<hir::HIRFunctionCall&>( *node );
				for( const hir::HIRNodeSharedPointer& arg : call.callArguments ) {
					this->collectFreeVariables( arg, boundNames, capturedNames, seenCaptures );
				}
				break;
			}
			case hir::HIRNodeKind::MethodCall: {
				hir::HIRMethodCall& methodCall = static_cast<hir::HIRMethodCall&>( *node );
				this->collectFreeVariables( methodCall.receiverObject, boundNames, capturedNames, seenCaptures );
				for( const hir::HIRNodeSharedPointer& arg : methodCall.callArguments ) {
					this->collectFreeVariables( arg, boundNames, capturedNames, seenCaptures );
				}
				break;
			}
			case hir::HIRNodeKind::Return: {
				hir::HIRReturn& ret = static_cast<hir::HIRReturn&>( *node );
				this->collectFreeVariables( ret.returnValueExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::Block: {
				hir::HIRBlock& block = static_cast<hir::HIRBlock&>( *node );
				for( const hir::HIRNodeSharedPointer& stmt : block.blockStatements ) {
					this->collectFreeVariables( stmt, boundNames, capturedNames, seenCaptures );
				}
				break;
			}
			case hir::HIRNodeKind::ExpressionStatement: {
				hir::HIRExpressionStatement& exprStmt = static_cast<hir::HIRExpressionStatement&>( *node );
				this->collectFreeVariables( exprStmt.expression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::FieldAccess: {
				hir::HIRFieldAccess& fieldAccess = static_cast<hir::HIRFieldAccess&>( *node );
				this->collectFreeVariables( fieldAccess.objectExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::IndexAccess: {
				hir::HIRIndexAccess& indexAccess = static_cast<hir::HIRIndexAccess&>( *node );
				this->collectFreeVariables( indexAccess.objectExpression, boundNames, capturedNames, seenCaptures );
				this->collectFreeVariables( indexAccess.indexExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::Cast: {
				hir::HIRCast& cast = static_cast<hir::HIRCast&>( *node );
				this->collectFreeVariables( cast.sourceExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::BoxUnion: {
				hir::HIRBoxUnion& boxNode = static_cast<hir::HIRBoxUnion&>( *node );
				this->collectFreeVariables( boxNode.sourceExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::VariableBinding: {
				hir::HIRVariableBinding& varBind = static_cast<hir::HIRVariableBinding&>( *node );
				this->collectFreeVariables( varBind.initializerExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::Assignment: {
				hir::HIRAssignment& assign = static_cast<hir::HIRAssignment&>( *node );
				this->collectFreeVariables( assign.targetExpression, boundNames, capturedNames, seenCaptures );
				this->collectFreeVariables( assign.valueExpression, boundNames, capturedNames, seenCaptures );
				break;
			}
			case hir::HIRNodeKind::If: {
				hir::HIRIf& ifNode = static_cast<hir::HIRIf&>( *node );
				this->collectFreeVariables( ifNode.branchCondition, boundNames, capturedNames, seenCaptures );
				if( ifNode.thenBranch != nullptr ) {
					this->collectFreeVariables( ifNode.thenBranch, boundNames, capturedNames, seenCaptures );
				}
				if( ifNode.elseBranch != nullptr ) {
					this->collectFreeVariables( ifNode.elseBranch, boundNames, capturedNames, seenCaptures );
				}
				break;
			}
			case hir::HIRNodeKind::Loop: {
				hir::HIRLoop& loop = static_cast<hir::HIRLoop&>( *node );
				this->collectFreeVariables( loop.loopCondition, boundNames, capturedNames, seenCaptures );
				this->collectFreeVariables( loop.loopInitializer, boundNames, capturedNames, seenCaptures );
				this->collectFreeVariables( loop.loopUpdate, boundNames, capturedNames, seenCaptures );
				this->collectFreeVariables( loop.iterableExpression, boundNames, capturedNames, seenCaptures );
				if( loop.loopBody != nullptr ) {
					this->collectFreeVariables( loop.loopBody, boundNames, capturedNames, seenCaptures );
				}
				break;
			}
			default:
				break;
		}
	}
	
	void MIRLowering::lowerNestedFunction( hir::HIRFunctionDefinition& hirNested ) {
		std::unordered_set<std::string> boundNames;
		for( const hir::HIRParameterDescriptor& param : hirNested.parameterDescriptors ) {
			boundNames.insert( param.parameterName );
		}
		std::vector<std::string> capturedNames;
		std::unordered_set<std::string> seenCaptures;
		if( hirNested.functionBody != nullptr ) {
			for( const hir::HIRNodeSharedPointer& stmt : hirNested.functionBody->blockStatements ) {
				this->collectFreeVariables( stmt, boundNames, capturedNames, seenCaptures );
			}
		}
		std::shared_ptr<MIRFunctionDefinition> savedFunction = this->currentFunction;
		std::shared_ptr<MIRBasicBlock> savedBlock = this->currentBlock;
		std::unordered_map<std::string, MIRVariableIdentifier> savedVarMap = this->variableNameMap;
		std::string savedClassName = this->currentClassName;
		std::string savedParentClassName = this->currentParentClassName;
		MIRInstructionIdentifier savedNextInstr = this->nextInstructionIdentifier;
		std::vector<hir::HIRNodeSharedPointer> savedDeferred = this->deferredStatements;
		std::deque<MIRCleanupEntry> savedCleanupStack = this->cleanupStack;
		std::shared_ptr<MIRFunctionDefinition> mirNested = std::make_shared<MIRFunctionDefinition>();
		mirNested->functionName = hirNested.functionName;
		mirNested->mangledFunctionName = hirNested.mangledName;
		mirNested->returnTypeDescriptor = hirNested.returnTypeDescriptor;
		mirNested->sourceLocation = hirNested.sourceLocation;
		mirNested->isStaticMethod = hirNested.isStaticMethod;
		mirNested->isGeneratorFunction = hirNested.isGeneratorFunction;
		mirNested->isAsyncFunction = hirNested.isAsyncFunction;
		mirNested->isNakedFunction = hirNested.isNakedMethod;
		this->currentFunction = mirNested;
		this->nextInstructionIdentifier = 0;
		this->variableNameMap.clear();
		this->deferredStatements.clear();
		this->cleanupStack.clear();
		this->currentClassName = "";
		this->currentParentClassName = "";
		std::shared_ptr<MIRBasicBlock> entry = mirNested->createBasicBlock( "entry" );
		this->switchToBlock( entry );
		mirNested->entryBlockIdentifier = entry->blockIdentifier;
		for( size_t paramIndex = 0; paramIndex < hirNested.parameterDescriptors.size(); paramIndex++ ) {
			const hir::HIRParameterDescriptor& paramDescriptor = hirNested.parameterDescriptors[paramIndex];
			if( paramDescriptor.isSelfParameter ) {
				continue;
			}
			semantic::TypeSharedPointer paramType = paramDescriptor.parameterType;
			if( paramDescriptor.isVariadicParameter ) {
				semantic::TypeSharedPointer elemType = paramType;
				if( paramType != nullptr && paramType->kind == semantic::Type::Kind::Array ) {
					elemType = std::static_pointer_cast<semantic::ArrayType>( paramType )->elementType;
				}
				mirNested->variadicParameterIndex = static_cast<int>( paramIndex );
				mirNested->variadicElementType = elemType;
			}
			else if( paramDescriptor.isKeywordParameter ) {
				mirNested->keywordParameterIndex = static_cast<int>( paramIndex );
				mirNested->keywordValueType = paramType;
			}
			MIRVariableIdentifier paramVar = mirNested->allocateVariable(
				paramDescriptor.parameterName, paramType, paramDescriptor.isMutableParameter
			);
			mirNested->variableDescriptorTable[paramVar].isParameterVariable = true;
			mirNested->parameterVariableIdentifiers.push_back( paramVar );
			this->variableNameMap[paramDescriptor.parameterName] = paramVar;
		}
		for( const std::string& captureName : capturedNames ) {
			MIRVariableIdentifier outerVar = savedVarMap[captureName];
			semantic::TypeSharedPointer captureType = nullptr;
			if( savedFunction->variableDescriptorTable.count( outerVar ) > 0 ) {
				captureType = savedFunction->variableDescriptorTable[outerVar].variableType;
			}
			MIRVariableIdentifier captureParam = mirNested->allocateVariable(
				captureName, captureType, false
			);
			mirNested->variableDescriptorTable[captureParam].isParameterVariable = true;
			mirNested->parameterVariableIdentifiers.push_back( captureParam );
			this->variableNameMap[captureName] = captureParam;
		}
		if( hirNested.functionBody != nullptr ) {
			this->lowerBlock( *hirNested.functionBody );
		}
		this->ensureBlockTerminated();
		this->currentModule->functionDefinitions.push_back( mirNested );
		this->currentFunction = savedFunction;
		this->currentBlock = savedBlock;
		this->variableNameMap = savedVarMap;
		this->currentClassName = savedClassName;
		this->currentParentClassName = savedParentClassName;
		this->nextInstructionIdentifier = savedNextInstr;
		this->deferredStatements = savedDeferred;
		this->cleanupStack = savedCleanupStack;
		this->nestedFunctionCaptures[hirNested.functionName] = capturedNames;
	}
	
	void MIRLowering::lowerClassDefinition( hir::HIRClassDefinition& hirClass ) {
		std::string classQualifiedName = hirClass.classQualifiedName.empty() == false
			? hirClass.classQualifiedName : hirClass.className;
		// Static fields are backed by module-level globals (not instance slots),
		// so they persist across static method calls and (re)initialization.
		for( const hir::HIRFieldDescriptor& fieldDescriptor : hirClass.fieldDescriptors ) {
			if( fieldDescriptor.isStaticField == false ) {
				continue;
			}
			std::string globalName = fmt::format( "{}.{}", classQualifiedName, fieldDescriptor.fieldName );
			MIRGlobalVariable mirGlobal;
			mirGlobal.variableName = globalName;
			mirGlobal.variableType = fieldDescriptor.fieldType;
			if( fieldDescriptor.defaultValueExpression != nullptr ) {
				const hir::HIRNodeSharedPointer& initExpr = fieldDescriptor.defaultValueExpression;
				if( initExpr->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::Integer;
					mirGlobal.initialValue.integerValue = intLit.integerValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::FloatLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRFloatLiteral& floatLit = static_cast<hir::HIRFloatLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::Float;
					mirGlobal.initialValue.floatValue = floatLit.floatValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::BooleanLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRBooleanLiteral& boolLit = static_cast<hir::HIRBooleanLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::Boolean;
					mirGlobal.initialValue.booleanValue = boolLit.booleanValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::StringLiteral ) {
					mirGlobal.hasInitializer = true;
					hir::HIRStringLiteral& strLit = static_cast<hir::HIRStringLiteral&>( *initExpr );
					mirGlobal.initialValue.kind = MIRModuleConstant::String;
					mirGlobal.initialValue.stringValue = strLit.stringValue;
				}
				else if( initExpr->nodeKind == hir::HIRNodeKind::NoneLiteral ) {
					mirGlobal.hasInitializer = true;
					mirGlobal.initialValue.kind = MIRModuleConstant::Null;
				}
			}
			this->currentModule->globalVariables[globalName] = mirGlobal;
			if( classQualifiedName != hirClass.className ) {
				std::string shortGlobalName = fmt::format( "{}.{}", hirClass.className, fieldDescriptor.fieldName );
				this->currentModule->globalVariables[shortGlobalName] = mirGlobal;
			}
		}
		std::string savedClassName = this->currentClassName;
		std::string savedParentClassName = this->currentParentClassName;
		this->currentClassName = hirClass.classQualifiedName.empty() == false
			? hirClass.classQualifiedName : hirClass.className;
		this->currentParentClassName = hirClass.parentClassQualifiedName;
		for( std::shared_ptr<hir::HIRFunctionDefinition>& methodDefinition : hirClass.methodDefinitions ) {
			if( methodDefinition != nullptr ) {
				this->lowerFunctionDefinition( *methodDefinition );
			}
		}
		this->currentClassName = savedClassName;
		this->currentParentClassName = savedParentClassName;
	}
	
	void MIRLowering::lowerStructDefinition( hir::HIRStructDefinition& hirStruct ) {
		std::string structLayoutKey = hirStruct.structQualifiedName.empty() == false
			? hirStruct.structQualifiedName : hirStruct.structName;
		TypeLayoutDescriptor typeLayout;
		typeLayout.typeQualifiedName = structLayoutKey;
		typeLayout.hasVirtualTable = false;
		int fieldIndex = 0;
		for( const hir::HIRFieldDescriptor& fieldDescriptor : hirStruct.fieldDescriptors ) {
			typeLayout.fieldByteOffsets.push_back( fieldIndex * 8 );
			typeLayout.fieldNames.push_back( fieldDescriptor.fieldName );
			typeLayout.fieldTypes.push_back( fieldDescriptor.fieldType );
			fieldIndex++;
		}
		typeLayout.typeSizeInBytes = fieldIndex * 8;
		typeLayout.typeAlignmentInBytes = 8;
		this->currentModule->typeLayoutTable[structLayoutKey] = typeLayout;
		if( structLayoutKey != hirStruct.structName ) {
			this->currentModule->typeLayoutTable[hirStruct.structName] = typeLayout;
		}
		std::string savedClassName = this->currentClassName;
		std::string savedParentClassName = this->currentParentClassName;
		this->currentClassName = hirStruct.structQualifiedName.empty() == false
			? hirStruct.structQualifiedName : hirStruct.structName;
		this->currentParentClassName = "";
		for( std::shared_ptr<hir::HIRFunctionDefinition>& methodDefinition : hirStruct.methodDefinitions ) {
			if( methodDefinition != nullptr ) {
				this->lowerFunctionDefinition( *methodDefinition );
			}
		}
		this->currentClassName = savedClassName;
		this->currentParentClassName = savedParentClassName;
	}
	
	void MIRLowering::lowerEnumMethodDefinitions( hir::HIREnumDefinition& hirEnum ) {
		std::string enumQualifiedName = hirEnum.enumQualifiedName.empty() == false
			? hirEnum.enumQualifiedName : hirEnum.enumName;
		semantic::EnumTypeSharedPointer enumDispatchType = nullptr;
		if( this->typeRegistry != nullptr ) {
			semantic::TypeSharedPointer enumLookup = this->typeRegistry->lookupType( enumQualifiedName );
			if( enumLookup == nullptr ) {
				enumLookup = this->typeRegistry->lookupType( hirEnum.enumName );
			}
			if( enumLookup != nullptr && enumLookup->kind == semantic::Type::Kind::Enum ) {
				enumDispatchType = std::static_pointer_cast<semantic::EnumType>( enumLookup );
			}
		}
		std::unordered_map<std::string, std::vector<std::pair<int64_t, std::shared_ptr<hir::HIRFunctionDefinition>>>> variantOverrides;
		for( size_t variantIndex = 0; variantIndex < hirEnum.variantDescriptors.size(); variantIndex++ ) {
			hir::HIREnumVariantDescriptor& variant = hirEnum.variantDescriptors[variantIndex];
			int64_t discriminant = static_cast<int64_t>( variantIndex );
			semantic::EnumVariantInfo* semanticVariant = enumDispatchType != nullptr
				? enumDispatchType->findVariant( variant.variantName ) : nullptr;
			if( semanticVariant != nullptr ) {
				discriminant = semanticVariant->discriminant;
			}
			else if( variant.backedValueExpression != nullptr &&
				variant.backedValueExpression->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
				hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *variant.backedValueExpression );
				discriminant = intLit.integerValue;
			}
			for( std::shared_ptr<hir::HIRFunctionDefinition>& variantMethod : variant.variantMethods ) {
				if( variantMethod != nullptr ) {
					variantOverrides[variantMethod->functionName].push_back( { discriminant, variantMethod } );
				}
			}
		}
		std::string savedClassName = this->currentClassName;
		std::string savedParentClassName = this->currentParentClassName;
		this->currentParentClassName = "";
		std::unordered_map<std::string, bool> handledMethodNames;
		for( std::shared_ptr<hir::HIRFunctionDefinition>& baseMethod : hirEnum.methodDefinitions ) {
			if( baseMethod == nullptr ) {
				continue;
			}
			std::string methodName = baseMethod->functionName;
			handledMethodNames[methodName] = true;
			std::string ownerName = baseMethod->ownerClassName.empty() == false ? baseMethod->ownerClassName : enumQualifiedName;
			std::unordered_map<std::string, std::vector<std::pair<int64_t, std::shared_ptr<hir::HIRFunctionDefinition>>>>::iterator overrideIt = variantOverrides.find( methodName );
			if( overrideIt == variantOverrides.end() || overrideIt->second.empty() ) {
				// Keep self typed as the Enum so codegen retains Enum identity
				// while using the backing integer ABI.
				this->lowerFunctionDefinition( *baseMethod );
				continue;
			}
			this->currentClassName = ownerName;
			std::string fullDispatchName = fmt::format( "{}.{}", ownerName, methodName );
			std::shared_ptr<MIRFunctionDefinition> dispatchFunction = std::make_shared<MIRFunctionDefinition>();
			dispatchFunction->functionName = fullDispatchName;
			dispatchFunction->returnTypeDescriptor = baseMethod->returnTypeDescriptor;
			std::shared_ptr<MIRFunctionDefinition> previousFunction = this->currentFunction;
			std::unordered_map<std::string, MIRVariableIdentifier> savedVariableNames = this->variableNameMap;
			this->variableNameMap.clear();
			this->currentFunction = dispatchFunction;
			std::shared_ptr<MIRBasicBlock> entryBlock = this->currentFunction->createBasicBlock( "entry" );
			this->switchToBlock( entryBlock );
			semantic::TypeSharedPointer enumBackingType = hirEnum.backedType;
			if( enumBackingType == nullptr ) {
				enumBackingType = std::make_shared<semantic::IntegerType>( 32, true );
			}
			semantic::TypeSharedPointer enumSelfType = enumDispatchType != nullptr
				? std::static_pointer_cast<semantic::Type>( enumDispatchType ) : enumBackingType;
			MIRVariableIdentifier selfParam = this->currentFunction->allocateVariable( semantic::qualname::identifier::Self, enumSelfType, false );
			dispatchFunction->parameterVariableIdentifiers.push_back( selfParam );
			for( size_t paramIdx = 1; paramIdx < baseMethod->parameterDescriptors.size(); paramIdx++ ) {
				hir::HIRParameterDescriptor& param = baseMethod->parameterDescriptors[paramIdx];
				MIRVariableIdentifier paramVar = this->currentFunction->allocateVariable(
					param.parameterName, param.parameterType, false
				);
				dispatchFunction->parameterVariableIdentifiers.push_back( paramVar );
			}
			this->variableNameMap[semantic::qualname::identifier::Self] = selfParam;
			std::shared_ptr<MIRBasicBlock> defaultBlock = this->currentFunction->createBasicBlock( "default" );
			MIRInstruction loadSelf( MIRInstructionKind::LoadVariable );
			loadSelf.sourceOperands.push_back( selfParam );
			loadSelf.operandType = enumBackingType;
			MIRVariableIdentifier selfValue = this->currentFunction->allocateVariable( "_self_val", enumBackingType, false );
			loadSelf.destinationVariable = selfValue;
			this->emitInstruction( loadSelf );
			MIRInstruction switchInstr( MIRInstructionKind::SwitchBranch );
			switchInstr.sourceOperands.push_back( selfValue );
			switchInstr.defaultSwitchTarget = defaultBlock->blockIdentifier;
			for( std::pair<int64_t, std::shared_ptr<hir::HIRFunctionDefinition>>& overridePair : overrideIt->second ) {
				int64_t discriminant = overridePair.first;
				std::shared_ptr<hir::HIRFunctionDefinition>& overrideMethod = overridePair.second;
				std::shared_ptr<MIRBasicBlock> caseBlock = this->currentFunction->createBasicBlock( fmt::format( "case.{}", discriminant ) );
				switchInstr.switchBranchTargets.push_back( { discriminant, caseBlock->blockIdentifier } );
				this->switchToBlock( caseBlock );
				if( overrideMethod->functionBody != nullptr ) {
					this->lowerBlock( *overrideMethod->functionBody );
				}
				if( this->currentBlock != nullptr &&
					( this->currentBlock->blockInstructions.empty() ||
					  this->currentBlock->blockInstructions.back().instructionKind != MIRInstructionKind::ReturnValue ) ) {
					MIRInstruction retVoid( MIRInstructionKind::ReturnValue );
					retVoid.sourceOperands.clear();
					this->emitTerminator( retVoid );
				}
			}
			this->switchToBlock( entryBlock );
			this->emitTerminator( switchInstr );
			this->switchToBlock( defaultBlock );
			if( baseMethod->functionBody != nullptr ) {
				this->lowerBlock( *baseMethod->functionBody );
			}
			if( this->currentBlock != nullptr &&
				( this->currentBlock->blockInstructions.empty() ||
				  this->currentBlock->blockInstructions.back().instructionKind != MIRInstructionKind::ReturnValue ) ) {
				MIRInstruction retVoid( MIRInstructionKind::ReturnValue );
				retVoid.sourceOperands.clear();
				this->emitTerminator( retVoid );
			}
			this->currentFunction = previousFunction;
			this->variableNameMap = savedVariableNames;
			this->currentModule->functionDefinitions.push_back( std::move( dispatchFunction ) );
		}
		for( std::pair<const std::string, std::vector<std::pair<int64_t, std::shared_ptr<hir::HIRFunctionDefinition>>>>& overrideEntry : variantOverrides ) {
			if( handledMethodNames.find( overrideEntry.first ) != handledMethodNames.end() || overrideEntry.second.empty() ) {
				continue;
			}
			std::shared_ptr<hir::HIRFunctionDefinition> templateMethod = overrideEntry.second.front().second;
			if( templateMethod == nullptr ) {
				continue;
			}
			std::string methodName = overrideEntry.first;
			std::string ownerName = templateMethod->ownerClassName.empty() == false ? templateMethod->ownerClassName : enumQualifiedName;
			this->currentClassName = ownerName;
			std::string fullDispatchName = fmt::format( "{}.{}", ownerName, methodName );
			std::shared_ptr<MIRFunctionDefinition> dispatchFunction = std::make_shared<MIRFunctionDefinition>();
			dispatchFunction->functionName = fullDispatchName;
			dispatchFunction->returnTypeDescriptor = templateMethod->returnTypeDescriptor;
			std::shared_ptr<MIRFunctionDefinition> previousFunction = this->currentFunction;
			std::unordered_map<std::string, MIRVariableIdentifier> savedVariableNames = this->variableNameMap;
			this->variableNameMap.clear();
			this->currentFunction = dispatchFunction;
			std::shared_ptr<MIRBasicBlock> entryBlock = this->currentFunction->createBasicBlock( "entry" );
			this->switchToBlock( entryBlock );
			semantic::TypeSharedPointer enumBackingType = hirEnum.backedType;
			if( enumBackingType == nullptr ) {
				enumBackingType = std::make_shared<semantic::IntegerType>( 32, true );
			}
			if( templateMethod->parameterDescriptors.empty() == false &&
				templateMethod->parameterDescriptors[0].isSelfParameter ) {
				semantic::TypeSharedPointer enumSelfType = enumDispatchType != nullptr
					? std::static_pointer_cast<semantic::Type>( enumDispatchType ) : enumBackingType;
				MIRVariableIdentifier selfParam = this->currentFunction->allocateVariable( semantic::qualname::identifier::Self, enumSelfType, false );
				dispatchFunction->parameterVariableIdentifiers.push_back( selfParam );
				this->variableNameMap[semantic::qualname::identifier::Self] = selfParam;
			}
			for( size_t paramIdx = 1; paramIdx < templateMethod->parameterDescriptors.size(); paramIdx++ ) {
				hir::HIRParameterDescriptor& param = templateMethod->parameterDescriptors[paramIdx];
				MIRVariableIdentifier paramVar = this->currentFunction->allocateVariable(
					param.parameterName, param.parameterType, false
				);
				dispatchFunction->parameterVariableIdentifiers.push_back( paramVar );
				this->variableNameMap[param.parameterName] = paramVar;
			}
			std::shared_ptr<MIRBasicBlock> defaultBlock = this->currentFunction->createBasicBlock( "default" );
			MIRVariableIdentifier selfValue = INVALID_VARIABLE_IDENTIFIER;
			std::unordered_map<std::string, MIRVariableIdentifier>::iterator selfLookup = this->variableNameMap.find( semantic::qualname::identifier::Self );
			if( selfLookup != this->variableNameMap.end() ) {
				MIRInstruction loadSelf( MIRInstructionKind::LoadVariable );
				loadSelf.sourceOperands.push_back( selfLookup->second );
				loadSelf.operandType = enumBackingType;
				selfValue = this->currentFunction->allocateVariable( "_self_val", enumBackingType, false );
				loadSelf.destinationVariable = selfValue;
				this->emitInstruction( loadSelf );
			}
			MIRInstruction switchInstr( MIRInstructionKind::SwitchBranch );
			if( selfValue != INVALID_VARIABLE_IDENTIFIER ) {
				switchInstr.sourceOperands.push_back( selfValue );
			}
			switchInstr.defaultSwitchTarget = defaultBlock->blockIdentifier;
			for( std::pair<int64_t, std::shared_ptr<hir::HIRFunctionDefinition>>& overridePair : overrideEntry.second ) {
				int64_t discriminant = overridePair.first;
				std::shared_ptr<hir::HIRFunctionDefinition>& overrideMethod = overridePair.second;
				std::shared_ptr<MIRBasicBlock> caseBlock = this->currentFunction->createBasicBlock( fmt::format( "case.{}", discriminant ) );
				switchInstr.switchBranchTargets.push_back( { discriminant, caseBlock->blockIdentifier } );
				this->switchToBlock( caseBlock );
				if( overrideMethod != nullptr && overrideMethod->functionBody != nullptr ) {
					this->lowerBlock( *overrideMethod->functionBody );
				}
				if( this->currentBlock != nullptr &&
					( this->currentBlock->blockInstructions.empty() ||
					  this->currentBlock->blockInstructions.back().instructionKind != MIRInstructionKind::ReturnValue ) ) {
					MIRInstruction retVoid( MIRInstructionKind::ReturnValue );
					retVoid.sourceOperands.clear();
					this->emitTerminator( retVoid );
				}
			}
			this->switchToBlock( entryBlock );
			this->emitTerminator( switchInstr );
			this->switchToBlock( defaultBlock );
			MIRInstruction defaultReturn( MIRInstructionKind::ReturnValue );
			defaultReturn.sourceOperands.clear();
			this->emitTerminator( defaultReturn );
			this->currentFunction = previousFunction;
			this->variableNameMap = savedVariableNames;
			this->currentModule->functionDefinitions.push_back( std::move( dispatchFunction ) );
		}
		this->currentClassName = savedClassName;
		this->currentParentClassName = savedParentClassName;
	}
	
	void MIRLowering::lowerBlock( hir::HIRBlock& hirBlock ) {
		std::unordered_map<std::string, MIRVariableIdentifier> savedVariableNameMap = this->variableNameMap;
		for( const hir::HIRNodeSharedPointer& statement : hirBlock.blockStatements ) {
			if( statement != nullptr ) {
				this->lowerStatement( statement );
			}
		}
		this->variableNameMap = savedVariableNameMap;
	}
	
	void MIRLowering::lowerStatement( const hir::HIRNodeSharedPointer& hirStatement ) {
		if( hirStatement == nullptr || this->currentBlock == nullptr ) {
			return;
		}
		if( this->currentBlock->isTerminated ) {
			return;
		}
		switch( hirStatement->nodeKind ) {
			case hir::HIRNodeKind::VariableBinding: {
				hir::HIRVariableBinding& binding = static_cast<hir::HIRVariableBinding&>( *hirStatement );
				MIRVariableIdentifier variableIdentifier = this->currentFunction->allocateVariable(
					binding.variableName,
					binding.variableType,
					binding.isMutableBinding
				);
				this->variableNameMap[binding.variableName] = variableIdentifier;
				MIRInstruction allocateInstruction( MIRInstructionKind::AllocateLocal );
				allocateInstruction.destinationVariable = variableIdentifier;
				allocateInstruction.operandType = binding.variableType;
				allocateInstruction.sourceLocation = binding.sourceLocation;
				this->emitInstruction( allocateInstruction );
				if( binding.initializerExpression != nullptr ) {
					MIRVariableIdentifier initializerValue = this->lowerExpression( binding.initializerExpression );
					MIRInstruction storeInstruction( MIRInstructionKind::StoreVariable );
					storeInstruction.destinationVariable = variableIdentifier;
					storeInstruction.sourceOperands.push_back( initializerValue );
					storeInstruction.sourceLocation = binding.sourceLocation;
					this->emitInstruction( storeInstruction );
				}
				break;
			}
			case hir::HIRNodeKind::Assignment: {
				hir::HIRAssignment& assignment = static_cast<hir::HIRAssignment&>( *hirStatement );
				MIRVariableIdentifier valueVariable = this->lowerExpression( assignment.valueExpression );
				MIRVariableIdentifier targetVariable = INVALID_VARIABLE_IDENTIFIER;
				std::string globalTargetName;
				if( assignment.targetExpression != nullptr &&
					assignment.targetExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
					hir::HIRIdentifier& targetIdentifier = static_cast<hir::HIRIdentifier&>( *assignment.targetExpression );
					std::unordered_map<std::string, MIRVariableIdentifier>::iterator targetLookup = this->variableNameMap.find( targetIdentifier.identifierName );
					if( targetLookup != this->variableNameMap.end() ) {
						targetVariable = targetLookup->second;
					}
					else if( this->currentModule->globalVariables.find( targetIdentifier.identifierName ) !=
							 this->currentModule->globalVariables.end() ) {
						globalTargetName = targetIdentifier.identifierName;
					}
					else {
						targetVariable = this->lowerImplicitFieldAddress(
							targetIdentifier.identifierName, assignment.targetExpression->resolvedType, assignment.sourceLocation
						);
					}
				}
				else if( assignment.targetExpression != nullptr &&
				         assignment.targetExpression->nodeKind == hir::HIRNodeKind::Dereference ) {
					hir::HIRDereference& derefTarget = static_cast<hir::HIRDereference&>( *assignment.targetExpression );
					MIRVariableIdentifier pointerVariable = this->lowerExpression( derefTarget.targetExpression );
					MIRVariableIdentifier storedValueVariable = valueVariable;
					if( assignment.assignmentOperator != token::Type::Assignment ) {
						MIRInstruction loadIndirect( MIRInstructionKind::DereferencePointer );
						loadIndirect.sourceOperands.push_back( pointerVariable );
						loadIndirect.operandType = assignment.targetExpression->resolvedType;
						loadIndirect.sourceLocation = assignment.sourceLocation;
						MIRVariableIdentifier loadedTarget = this->currentFunction->allocateVariable( "_compound_lhs", assignment.targetExpression->resolvedType, false );
						loadIndirect.destinationVariable = loadedTarget;
						this->emitInstruction( loadIndirect );
						MIRInstructionKind arithmeticKind = MIRInstructionKind::AddInteger;
						std::function<bool( const semantic::TypeSharedPointer& )> isFloatTypeCheck = []( const semantic::TypeSharedPointer& type ) -> bool {
							return type != nullptr && ( 
								type->kind == semantic::Type::Kind::Float ||
								( 
									type->kind == semantic::Type::Kind::Class &&
									( 
										type->name == semantic::qualname::classes::Float::Name || type->name == semantic::qualname::classes::Double::Name ||
										type->name == semantic::qualname::classes::f32::Name || type->name == semantic::qualname::classes::f64::Name 
									) 
								) 
							);
						};
						bool isFloatOp = ( assignment.valueExpression != nullptr &&
							isFloatTypeCheck( assignment.valueExpression->resolvedType ) ) ||
							( assignment.targetExpression != nullptr &&
							isFloatTypeCheck( assignment.targetExpression->resolvedType ) );
						switch( assignment.assignmentOperator ) {
							case token::Type::PlusAssignment:
								arithmeticKind = isFloatOp ? MIRInstructionKind::AddFloat : MIRInstructionKind::AddInteger;
								break;
							case token::Type::MinusAssignment:
								arithmeticKind = isFloatOp ? MIRInstructionKind::SubtractFloat : MIRInstructionKind::SubtractInteger;
								break;
							case token::Type::StarAssignment:
								arithmeticKind = isFloatOp ? MIRInstructionKind::MultiplyFloat : MIRInstructionKind::MultiplyInteger;
								break;
							case token::Type::SlashAssignment:
								arithmeticKind = isFloatOp ? MIRInstructionKind::DivideFloat : MIRInstructionKind::DivideInteger;
								break;
							case token::Type::PercentAssignment:
								arithmeticKind = MIRInstructionKind::ModuloInteger;
								break;
							case token::Type::AmpersandAssignment:
								arithmeticKind = MIRInstructionKind::BitwiseAnd;
								break;
							case token::Type::PipeAssignment:
								arithmeticKind = MIRInstructionKind::BitwiseOr;
								break;
							case token::Type::CaretAssignment:
								arithmeticKind = MIRInstructionKind::BitwiseXor;
								break;
							case token::Type::ShiftLeftAssignment:
								arithmeticKind = MIRInstructionKind::ShiftLeft;
								break;
							case token::Type::ShiftRightAssignment:
								arithmeticKind = MIRInstructionKind::ShiftRight;
								break;
							default:
								break;
						}
						MIRInstruction arithmeticInstruction( arithmeticKind );
						arithmeticInstruction.sourceOperands.push_back( loadedTarget );
						arithmeticInstruction.sourceOperands.push_back( valueVariable );
						arithmeticInstruction.operandType = assignment.valueExpression != nullptr
							? assignment.valueExpression->resolvedType 
							: assignment.targetExpression->resolvedType;
						arithmeticInstruction.sourceLocation = assignment.sourceLocation;
						arithmeticInstruction.landingPadTarget = this->activeLandingPad;
						arithmeticInstruction.destinationVariable = this->currentFunction->allocateVariable( "_compound_result", arithmeticInstruction.operandType, false );
						storedValueVariable = this->emitInstruction( arithmeticInstruction );
					}
					MIRInstruction storeIndirect( MIRInstructionKind::StoreIndirect );
					storeIndirect.sourceOperands.push_back( pointerVariable );
					storeIndirect.sourceOperands.push_back( storedValueVariable );
					storeIndirect.operandType = assignment.targetExpression->resolvedType;
					storeIndirect.sourceLocation = assignment.sourceLocation;
					this->emitInstruction( storeIndirect );
					break;
				}
				else if( assignment.targetExpression != nullptr &&
				         assignment.targetExpression->nodeKind == hir::HIRNodeKind::FieldAccess ) {
					hir::HIRFieldAccess& fieldTarget = static_cast<hir::HIRFieldAccess&>( *assignment.targetExpression );
					bool isStaticFieldTarget = false;
					semantic::TypeSharedPointer fieldTargetType = fieldTarget.objectExpression->resolvedType;
					if( fieldTargetType == nullptr && fieldTarget.objectExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
						hir::HIRIdentifier& fieldTargetIdentifier = static_cast<hir::HIRIdentifier&>( *fieldTarget.objectExpression );
						if( this->typeRegistry != nullptr ) {
							semantic::TypeSharedPointer lookedUpType = this->typeRegistry->lookupType( fieldTargetIdentifier.identifierName );
							if( lookedUpType == nullptr ) {
								for( const std::pair<const std::string, semantic::TypeSharedPointer>& typeEntry : this->typeRegistry->getUserTypes() ) {
									if( typeEntry.second != nullptr && typeEntry.second->name == fieldTargetIdentifier.identifierName &&
										typeEntry.second->kind == semantic::Type::Kind::Class ) {
										lookedUpType = typeEntry.second;
										break;
									}
								}
							}
							if( lookedUpType != nullptr ) {
								fieldTargetType = lookedUpType;
							}
						}
					}
					if( fieldTargetType != nullptr && fieldTargetType->kind == semantic::Type::Kind::Class ) {
						semantic::ClassTypeSharedPointer fieldClassType = std::dynamic_pointer_cast<semantic::ClassType>( fieldTargetType );
						if( fieldClassType != nullptr ) {
							semantic::FieldInfo* staticFieldInfo = fieldClassType->findField( fieldTarget.fieldName );
							if( staticFieldInfo != nullptr && staticFieldInfo->isStatic ) {
								isStaticFieldTarget = true;
								globalTargetName = fmt::format( "{}.{}", fieldTargetType->qualified.empty() == false
									? fieldTargetType->qualified
									: fieldTargetType->name, fieldTarget.fieldName );
							}
						}
					}
					if( isStaticFieldTarget ) {
						targetVariable = this->currentFunction->allocateVariable(
							"_static_lhs", assignment.targetExpression->resolvedType, false
						);
						MIRInstruction staticLoad( MIRInstructionKind::LoadVariable );
						staticLoad.destinationVariable = targetVariable;
						staticLoad.calledFunctionQualifiedName = fmt::format( "@{}", globalTargetName );
						staticLoad.sourceLocation = assignment.sourceLocation;
						this->emitInstruction( staticLoad );
					}
					else {
						targetVariable = this->lowerExpression( assignment.targetExpression );
					}
				}
				else {
					targetVariable = this->lowerExpression( assignment.targetExpression );
				}
				if( assignment.assignmentOperator != token::Type::Assignment && ( targetVariable != INVALID_VARIABLE_IDENTIFIER || globalTargetName.empty() == false ) ) {
					MIRInstruction loadInstruction( MIRInstructionKind::LoadVariable );
					loadInstruction.destinationVariable = this->currentFunction->allocateVariable( "_compound_lhs", assignment.targetExpression->resolvedType, false );
					if( globalTargetName.empty() == false ) {
						loadInstruction.calledFunctionQualifiedName = fmt::format( "@{}", globalTargetName );
					}
					else {
						loadInstruction.sourceOperands.push_back( targetVariable );
					}
					loadInstruction.sourceLocation = assignment.sourceLocation;
					MIRVariableIdentifier loadedTarget = this->emitInstruction( loadInstruction );
					MIRInstructionKind arithmeticKind = MIRInstructionKind::AddInteger;
					std::function<bool( const semantic::TypeSharedPointer& type )> isFloatTypeCheck = []( const semantic::TypeSharedPointer& type ) -> bool {
						return type != nullptr && ( 
							type->kind == semantic::Type::Kind::Float ||
							( 
								type->kind == semantic::Type::Kind::Class &&
								( 
									type->name == semantic::qualname::classes::Float::Name || type->name == semantic::qualname::classes::Double::Name ||
									type->name == semantic::qualname::classes::f32::Name || type->name == semantic::qualname::classes::f64::Name 
								) 
							) 
						);
					};
					bool isFloatOp = ( assignment.valueExpression != nullptr &&
						isFloatTypeCheck( assignment.valueExpression->resolvedType ) ) ||
						( assignment.targetExpression != nullptr &&
						isFloatTypeCheck( assignment.targetExpression->resolvedType ) );
					switch( assignment.assignmentOperator ) {
						case token::Type::PlusAssignment:
							arithmeticKind = isFloatOp ? MIRInstructionKind::AddFloat : MIRInstructionKind::AddInteger;
							break;
						case token::Type::MinusAssignment:
							arithmeticKind = isFloatOp ? MIRInstructionKind::SubtractFloat : MIRInstructionKind::SubtractInteger;
							break;
						case token::Type::StarAssignment:
							arithmeticKind = isFloatOp ? MIRInstructionKind::MultiplyFloat : MIRInstructionKind::MultiplyInteger;
							break;
						case token::Type::SlashAssignment:
							arithmeticKind = isFloatOp ? MIRInstructionKind::DivideFloat : MIRInstructionKind::DivideInteger;
							break;
						case token::Type::PercentAssignment:
							arithmeticKind = MIRInstructionKind::ModuloInteger;
							break;
						case token::Type::AmpersandAssignment:
							arithmeticKind = MIRInstructionKind::BitwiseAnd;
							break;
						case token::Type::PipeAssignment:
							arithmeticKind = MIRInstructionKind::BitwiseOr;
							break;
						case token::Type::CaretAssignment:
							arithmeticKind = MIRInstructionKind::BitwiseXor;
							break;
						case token::Type::ShiftLeftAssignment:
							arithmeticKind = MIRInstructionKind::ShiftLeft;
							break;
						case token::Type::ShiftRightAssignment:
							arithmeticKind = MIRInstructionKind::ShiftRight;
							break;
						default:
							break;
					}
					bool isStringCompound = ( assignment.targetExpression != nullptr &&
						assignment.targetExpression->resolvedType != nullptr &&
						( assignment.targetExpression->resolvedType->kind == semantic::Type::Kind::String ||
						  ( assignment.targetExpression->resolvedType->kind == semantic::Type::Kind::Class &&
						    assignment.targetExpression->resolvedType->name == semantic::qualname::classes::string::Name ) ) ) ||
						( assignment.valueExpression != nullptr &&
						assignment.valueExpression->resolvedType != nullptr &&
						( assignment.valueExpression->resolvedType->kind == semantic::Type::Kind::String ||
						  ( assignment.valueExpression->resolvedType->kind == semantic::Type::Kind::Class &&
						    assignment.valueExpression->resolvedType->name == semantic::qualname::classes::string::Name ) ) );
					if( isStringCompound && assignment.assignmentOperator == token::Type::PlusAssignment ) {
						MIRInstruction concatInstruction( MIRInstructionKind::CallFunction );
						concatInstruction.calledFunctionQualifiedName = semantic::qualname::classes::string::methods::Concat;
						concatInstruction.sourceOperands.push_back( loadedTarget );
						concatInstruction.sourceOperands.push_back( valueVariable );
						semantic::TypeSharedPointer concatResultType = assignment.valueExpression != nullptr ? assignment.valueExpression->resolvedType : nullptr;
						if( concatResultType == nullptr ) {
							concatResultType = std::make_shared<semantic::Type>( semantic::Type::Kind::String, semantic::qualname::classes::string::Name );
						}
						concatInstruction.operandType = concatResultType;
						concatInstruction.sourceLocation = assignment.sourceLocation;
						concatInstruction.destinationVariable = this->currentFunction->allocateVariable( "_compound_result", concatResultType, false );
						valueVariable = this->emitInstruction( concatInstruction );
					}
					else {
						MIRInstruction arithmeticInstruction( arithmeticKind );
						arithmeticInstruction.sourceOperands.push_back( loadedTarget );
						arithmeticInstruction.sourceOperands.push_back( valueVariable );
						arithmeticInstruction.operandType = assignment.valueExpression != nullptr ? assignment.valueExpression->resolvedType : nullptr;
						arithmeticInstruction.sourceLocation = assignment.sourceLocation;
						arithmeticInstruction.landingPadTarget = this->activeLandingPad;
						arithmeticInstruction.destinationVariable = this->currentFunction->allocateVariable( "_compound_result", assignment.valueExpression != nullptr ? assignment.valueExpression->resolvedType : nullptr, false );
						valueVariable = this->emitInstruction( arithmeticInstruction );
					}
				}
				MIRInstruction storeInstruction( MIRInstructionKind::StoreVariable );
				if( globalTargetName.empty() == false ) {
					storeInstruction.calledFunctionQualifiedName = fmt::format( "@{}", globalTargetName );
				}
				else {
					storeInstruction.destinationVariable = targetVariable;
				}
				storeInstruction.sourceOperands.push_back( valueVariable );
				storeInstruction.sourceLocation = assignment.sourceLocation;
				this->emitInstruction( storeInstruction );
				break;
			}
			case hir::HIRNodeKind::Return: {
				hir::HIRReturn& returnNode = static_cast<hir::HIRReturn&>( *hirStatement );
				MIRVariableIdentifier returnValue = INVALID_VARIABLE_IDENTIFIER;
				if( returnNode.returnValueExpression != nullptr ) {
					returnValue = this->lowerExpression( returnNode.returnValueExpression );
				}
				this->emitDeferredStatements();
				if( this->cleanupStack.empty() == false ) {
					this->unwindCleanupForAbruptExit( 2, returnValue, INVALID_BLOCK_IDENTIFIER, 0 );
					break;
				}
				MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
				returnInstruction.sourceLocation = returnNode.sourceLocation;
				if( returnValue != INVALID_VARIABLE_IDENTIFIER ) {
					returnInstruction.sourceOperands.push_back( returnValue );
				}
				this->emitTerminator( returnInstruction );
				break;
			}
			case hir::HIRNodeKind::If: {
				hir::HIRIf& ifNode = static_cast<hir::HIRIf&>( *hirStatement );
				this->lowerIf( ifNode );
				break;
			}
			case hir::HIRNodeKind::Loop: {
				hir::HIRLoop& loopNode = static_cast<hir::HIRLoop&>( *hirStatement );
				this->lowerLoop( loopNode );
				break;
			}
			case hir::HIRNodeKind::Match: {
				hir::HIRMatch& matchNode = static_cast<hir::HIRMatch&>( *hirStatement );
				this->lowerMatch( matchNode );
				break;
			}
			case hir::HIRNodeKind::Switch: {
				hir::HIRSwitch& switchNode = static_cast<hir::HIRSwitch&>( *hirStatement );
				this->lowerSwitch( switchNode );
				break;
			}
			case hir::HIRNodeKind::TryCatch: {
				hir::HIRTryCatch& tryCatchNode = static_cast<hir::HIRTryCatch&>( *hirStatement );
				this->lowerTryCatch( tryCatchNode );
				break;
			}
			case hir::HIRNodeKind::Defer: {
				hir::HIRDefer& deferNode = static_cast<hir::HIRDefer&>( *hirStatement );
				this->lowerDefer( deferNode );
				break;
			}
			case hir::HIRNodeKind::Throw: {
				hir::HIRThrow& throwNode = static_cast<hir::HIRThrow&>( *hirStatement );
				MIRVariableIdentifier thrownValue = this->lowerExpression( throwNode.thrownExpression );
				MIRInstruction throwInstruction( MIRInstructionKind::ThrowException );
				throwInstruction.sourceOperands.push_back( thrownValue );
				throwInstruction.sourceLocation = throwNode.sourceLocation;
				if( throwNode.thrownExpression != nullptr && throwNode.thrownExpression->resolvedType != nullptr ) {
					throwInstruction.calledFunctionQualifiedName = throwNode.thrownExpression->resolvedType->qualified.empty() == false
						? throwNode.thrownExpression->resolvedType->qualified
						: throwNode.thrownExpression->resolvedType->name;
				}
				if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
					throwInstruction.landingPadTarget = this->activeLandingPad;
				}
				this->emitTerminator( throwInstruction );
				break;
			}
			case hir::HIRNodeKind::Delete: {
				hir::HIRDelete& deleteNode = static_cast<hir::HIRDelete&>( *hirStatement );
				MIRVariableIdentifier targetVariable = this->lowerExpression( deleteNode.targetExpression );
				MIRInstruction freeInstruction( MIRInstructionKind::HeapFree );
				freeInstruction.sourceOperands.push_back( targetVariable );
				freeInstruction.sourceLocation = deleteNode.sourceLocation;
				this->emitInstruction( freeInstruction );
				break;
			}
			case hir::HIRNodeKind::Break: {
				if( this->loopContextStack.empty() == false ) {
					LoopContext& loopContext = this->loopContextStack.top();
					for( size_t deferIndex = this->deferredStatements.size(); deferIndex > loopContext.deferCountAtEntry; --deferIndex ) {
						this->lowerStatement( this->deferredStatements[deferIndex - 1] );
					}
					MIRBlockIdentifier breakTarget = loopContext.exitBlockIdentifier;
					size_t targetLoopDepth = this->loopContextStack.size() - 1;
					if( this->hasCleanupInsideLoop( targetLoopDepth ) ) {
						this->unwindCleanupForAbruptExit( 3, INVALID_VARIABLE_IDENTIFIER, breakTarget, targetLoopDepth );
						break;
					}
					MIRInstruction jumpInstruction( MIRInstructionKind::JumpUnconditional );
					jumpInstruction.trueBranchTarget = breakTarget;
					jumpInstruction.sourceLocation = hirStatement->sourceLocation;
					this->emitTerminator( jumpInstruction );
				}
				break;
			}
			case hir::HIRNodeKind::Continue: {
				if( this->loopContextStack.empty() == false ) {
					LoopContext& loopContext = this->loopContextStack.top();
					for( size_t deferIndex = this->deferredStatements.size(); deferIndex > loopContext.deferCountAtEntry; --deferIndex ) {
						this->lowerStatement( this->deferredStatements[deferIndex - 1] );
					}
					MIRBlockIdentifier continueTarget = loopContext.updateBlockIdentifier;
					if( continueTarget == INVALID_BLOCK_IDENTIFIER ) {
						continueTarget = loopContext.headerBlockIdentifier;
					}
					size_t targetLoopDepth = this->loopContextStack.size() - 1;
					if( this->hasCleanupInsideLoop( targetLoopDepth ) ) {
						this->unwindCleanupForAbruptExit( 4, INVALID_VARIABLE_IDENTIFIER, continueTarget, targetLoopDepth );
						break;
					}
					MIRInstruction jumpInstruction( MIRInstructionKind::JumpUnconditional );
					jumpInstruction.trueBranchTarget = continueTarget;
					jumpInstruction.sourceLocation = hirStatement->sourceLocation;
					this->emitTerminator( jumpInstruction );
				}
				break;
			}
			case hir::HIRNodeKind::ExpressionStatement: {
				hir::HIRExpressionStatement& exprStatement = static_cast<hir::HIRExpressionStatement&>( *hirStatement );
				if( exprStatement.expression != nullptr ) {
					this->lowerExpression( exprStatement.expression );
				}
				break;
			}
			case hir::HIRNodeKind::InlineAssembly: {
				hir::HIRInlineAssembly& asmNode = static_cast<hir::HIRInlineAssembly&>( *hirStatement );
				MIRInstruction asmInstruction( MIRInstructionKind::InlineAssembly );
				asmInstruction.assemblyTemplate = asmNode.assemblyTemplate;
				asmInstruction.assemblyIsVolatile = asmNode.isVolatile;
				asmInstruction.assemblyClobbers = asmNode.clobberRegisters;
				for( const hir::HIRAsmOperand& outputOperand : asmNode.outputOperands ) {
					asmInstruction.assemblyOutputConstraints.push_back( outputOperand.constraintString );
					if( outputOperand.boundExpression != nullptr ) {
						MIRVariableIdentifier outputVariable = INVALID_VARIABLE_IDENTIFIER;
						if( outputOperand.boundExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
							hir::HIRIdentifier& outputIdentifier = static_cast<hir::HIRIdentifier&>( *outputOperand.boundExpression );
							std::unordered_map<std::string, MIRVariableIdentifier>::iterator outputLookup = this->variableNameMap.find( outputIdentifier.identifierName );
							if( outputLookup != this->variableNameMap.end() ) {
								outputVariable = outputLookup->second;
							}
						}
						else if( outputOperand.boundExpression->nodeKind == hir::HIRNodeKind::FieldAccess ) {
							outputVariable = this->lowerExpression( outputOperand.boundExpression );
						}
						if( outputVariable == INVALID_VARIABLE_IDENTIFIER ) {
							outputVariable = this->lowerExpression( outputOperand.boundExpression );
						}
						asmInstruction.assemblyOutputVariables.push_back( outputVariable );
					}
				}
				for( const hir::HIRAsmOperand& inputOperand : asmNode.inputOperands ) {
					asmInstruction.assemblyInputConstraints.push_back( inputOperand.constraintString );
					if( inputOperand.boundExpression != nullptr ) {
						MIRVariableIdentifier inputVariable = this->lowerExpression( inputOperand.boundExpression );
						asmInstruction.assemblyInputVariables.push_back( inputVariable );
					}
				}
				asmInstruction.sourceLocation = asmNode.sourceLocation;
				this->emitInstruction( asmInstruction );
				break;
			}
			case hir::HIRNodeKind::UnsafeBlock: {
				hir::HIRUnsafeBlock& unsafeBlock = static_cast<hir::HIRUnsafeBlock&>( *hirStatement );
				if( unsafeBlock.unsafeBody != nullptr ) {
					this->lowerBlock( *unsafeBlock.unsafeBody );
				}
				break;
			}
			case hir::HIRNodeKind::Block: {
				hir::HIRBlock& innerBlock = static_cast<hir::HIRBlock&>( *hirStatement );
				this->lowerBlock( innerBlock );
				break;
			}
			case hir::HIRNodeKind::Yield: {
				hir::HIRYield& yieldNode = static_cast<hir::HIRYield&>( *hirStatement );
				MIRInstruction yieldInstruction( MIRInstructionKind::Yield );
				if( yieldNode.yieldedExpression != nullptr ) {
					MIRVariableIdentifier yieldedValue = this->lowerExpression( yieldNode.yieldedExpression );
					yieldInstruction.sourceOperands.push_back( yieldedValue );
				}
				this->emitInstruction( yieldInstruction );
				break;
			}
			case hir::HIRNodeKind::Pass:
			case hir::HIRNodeKind::Drop:
				break;
			default:
				break;
		}
	}
	
	void MIRLowering::lowerIf( hir::HIRIf& hirIf ) {
		MIRVariableIdentifier conditionVariable = this->lowerExpression( hirIf.branchCondition );
		std::shared_ptr<MIRBasicBlock> thenBlock = this->currentFunction->createBasicBlock( "if.then" );
		std::shared_ptr<MIRBasicBlock> mergeBlock = this->currentFunction->createBasicBlock( "if.merge" );
		std::shared_ptr<MIRBasicBlock> elseBlock = nullptr;
		if( hirIf.elseBranch != nullptr ) {
			elseBlock = this->currentFunction->createBasicBlock( "if.else" );
		}
		MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
		branchInstruction.sourceOperands.push_back( conditionVariable );
		branchInstruction.trueBranchTarget = thenBlock->blockIdentifier;
		branchInstruction.falseBranchTarget = ( elseBlock != nullptr ) ? elseBlock->blockIdentifier : mergeBlock->blockIdentifier;
		branchInstruction.sourceLocation = hirIf.sourceLocation;
		this->emitTerminator( branchInstruction );
		this->switchToBlock( thenBlock );
		if( hirIf.thenBranch != nullptr ) {
			this->lowerBlock( *hirIf.thenBranch );
		}
		if( this->currentBlock->isTerminated == false ) {
			MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
			jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
			this->emitTerminator( jumpToMerge );
		}
		if( elseBlock != nullptr && hirIf.elseBranch != nullptr ) {
			this->switchToBlock( elseBlock );
			if( hirIf.elseBranch->nodeKind == hir::HIRNodeKind::If ) {
				hir::HIRIf& nestedIf = static_cast<hir::HIRIf&>( *hirIf.elseBranch );
				this->lowerIf( nestedIf );
			}
			else if( hirIf.elseBranch->nodeKind == hir::HIRNodeKind::Block ) {
				hir::HIRBlock& elseBodyBlock = static_cast<hir::HIRBlock&>( *hirIf.elseBranch );
				this->lowerBlock( elseBodyBlock );
			}
			if( this->currentBlock->isTerminated == false ) {
				MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
				jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
				this->emitTerminator( jumpToMerge );
			}
		}
		this->switchToBlock( mergeBlock );
	}
	
	void MIRLowering::lowerLoop( hir::HIRLoop& hirLoop ) {
		
		// Desugar range-for: for Type var in start..end → init + condition + body + update
		if( hirLoop.isIteratorLoop && hirLoop.iterableExpression != nullptr &&
			hirLoop.iterableExpression->nodeKind == hir::HIRNodeKind::RangeExpression ) {
			hir::HIRRangeExpression& rangeExpression = static_cast<hir::HIRRangeExpression&>( *hirLoop.iterableExpression );
			semantic::TypeSharedPointer loopVariableType = hirLoop.loopVariableType;
			if( loopVariableType == nullptr ) {
				loopVariableType = rangeExpression.rangeStart != nullptr
					? rangeExpression.rangeStart->resolvedType : nullptr;
			}
			MIRVariableIdentifier loopVariable = this->currentFunction->allocateVariable(
				hirLoop.loopVariableName, loopVariableType, true
			);
			this->variableNameMap[hirLoop.loopVariableName] = loopVariable;
			MIRInstruction allocateInstruction( MIRInstructionKind::AllocateLocal );
			allocateInstruction.destinationVariable = loopVariable;
			allocateInstruction.operandType = loopVariableType;
			allocateInstruction.sourceLocation = hirLoop.sourceLocation;
			this->emitInstruction( allocateInstruction );
			MIRVariableIdentifier startValue = this->lowerExpression( rangeExpression.rangeStart );
			MIRInstruction storeStart( MIRInstructionKind::StoreVariable );
			storeStart.destinationVariable = loopVariable;
			storeStart.sourceOperands.push_back( startValue );
			this->emitInstruction( storeStart );
			MIRVariableIdentifier endValue = this->lowerExpression( rangeExpression.rangeEnd );
			std::shared_ptr<MIRBasicBlock> headerBlock = this->currentFunction->createBasicBlock( "range.header" );
			std::shared_ptr<MIRBasicBlock> bodyBlock = this->currentFunction->createBasicBlock( "range.body" );
			std::shared_ptr<MIRBasicBlock> updateBlock = this->currentFunction->createBasicBlock( "range.update" );
			std::shared_ptr<MIRBasicBlock> exitBlock = this->currentFunction->createBasicBlock( "range.exit" );
			MIRInstruction jumpToHeader( MIRInstructionKind::JumpUnconditional );
			jumpToHeader.trueBranchTarget = headerBlock->blockIdentifier;
			this->emitTerminator( jumpToHeader );
			
			// Header: loopVar < end (or <= for inclusive)
			this->switchToBlock( headerBlock );
			MIRInstruction loadLoopVar( MIRInstructionKind::LoadVariable );
			loadLoopVar.sourceOperands.push_back( loopVariable );
			loadLoopVar.calledFunctionQualifiedName = hirLoop.loopVariableName;
			loadLoopVar.operandType = loopVariableType;
			MIRVariableIdentifier currentValue = this->currentFunction->allocateVariable( "_range_cur", loopVariableType, false );
			loadLoopVar.destinationVariable = currentValue;
			this->emitInstruction( loadLoopVar );
			MIRInstructionKind compareKind = rangeExpression.isInclusive ? MIRInstructionKind::CompareLessEqual : MIRInstructionKind::CompareLessThan;
			MIRInstruction compareInstruction( compareKind );
			compareInstruction.sourceOperands.push_back( currentValue );
			compareInstruction.sourceOperands.push_back( endValue );
			MIRVariableIdentifier conditionResult = this->currentFunction->allocateVariable( "_range_cond", nullptr, false );
			compareInstruction.destinationVariable = conditionResult;
			this->emitInstruction( compareInstruction );
			MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
			branchInstruction.sourceOperands.push_back( conditionResult );
			branchInstruction.trueBranchTarget = bodyBlock->blockIdentifier;
			branchInstruction.falseBranchTarget = exitBlock->blockIdentifier;
			this->emitTerminator( branchInstruction );
			LoopContext loopContext;
			loopContext.headerBlockIdentifier = headerBlock->blockIdentifier;
			loopContext.exitBlockIdentifier = exitBlock->blockIdentifier;
			loopContext.updateBlockIdentifier = updateBlock->blockIdentifier;
			loopContext.deferCountAtEntry = this->deferredStatements.size();
			this->loopContextStack.push( loopContext );
			this->switchToBlock( bodyBlock );
			if( hirLoop.loopBody != nullptr ) {
				this->lowerBlock( *hirLoop.loopBody );
			}
			if( this->currentBlock->isTerminated == false ) {
				for( size_t deferIndex = this->deferredStatements.size(); deferIndex > loopContext.deferCountAtEntry; --deferIndex ) {
					this->lowerStatement( this->deferredStatements[deferIndex - 1] );
				}
				MIRInstruction jumpToUpdate( MIRInstructionKind::JumpUnconditional );
				jumpToUpdate.trueBranchTarget = updateBlock->blockIdentifier;
				this->emitTerminator( jumpToUpdate );
			}
			this->switchToBlock( updateBlock );
			MIRInstruction reloadVar( MIRInstructionKind::LoadVariable );
			reloadVar.sourceOperands.push_back( loopVariable );
			reloadVar.calledFunctionQualifiedName = hirLoop.loopVariableName;
			reloadVar.operandType = loopVariableType;
			MIRVariableIdentifier reloadedValue = this->currentFunction->allocateVariable( "_range_reload", loopVariableType, false );
			reloadVar.destinationVariable = reloadedValue;
			this->emitInstruction( reloadVar );
			MIRInstruction oneConstant( MIRInstructionKind::ConstantInteger );
			oneConstant.integerConstantValue = 1;
			oneConstant.operandType = loopVariableType;
			MIRVariableIdentifier oneValue = this->currentFunction->allocateVariable( "_range_step", loopVariableType, false );
			oneConstant.destinationVariable = oneValue;
			this->emitInstruction( oneConstant );
			MIRInstruction incrementInstruction( MIRInstructionKind::AddInteger );
			incrementInstruction.sourceOperands.push_back( reloadedValue );
			incrementInstruction.sourceOperands.push_back( oneValue );
			incrementInstruction.operandType = loopVariableType;
			MIRVariableIdentifier incrementedValue = this->currentFunction->allocateVariable( "_range_next", loopVariableType, false );
			incrementInstruction.destinationVariable = incrementedValue;
			this->emitInstruction( incrementInstruction );
			MIRInstruction storeIncremented( MIRInstructionKind::StoreVariable );
			storeIncremented.destinationVariable = loopVariable;
			storeIncremented.sourceOperands.push_back( incrementedValue );
			this->emitInstruction( storeIncremented );
			MIRInstruction jumpBackToHeader( MIRInstructionKind::JumpUnconditional );
			jumpBackToHeader.trueBranchTarget = headerBlock->blockIdentifier;
			this->emitTerminator( jumpBackToHeader );
			this->loopContextStack.pop();
			this->switchToBlock( exitBlock );
			return;
		}
		
		// Iterator-based for-in: for Type var in iterableObject
		// Desugars to: while iterableObject.has { var = iterableObject.next; body }
		if( hirLoop.isIteratorLoop && hirLoop.iterableExpression != nullptr ) {
			MIRVariableIdentifier iterableVariable = this->lowerExpression( hirLoop.iterableExpression );
			std::string iteratorClassName;
			if( hirLoop.iterableExpression->resolvedType != nullptr ) {
				iteratorClassName = hirLoop.iterableExpression->resolvedType->qualified.empty() == false ? hirLoop.iterableExpression->resolvedType->qualified : hirLoop.iterableExpression->resolvedType->name;
				size_t genericBracketPosition = iteratorClassName.find( '<' );
				if( genericBracketPosition != std::string::npos ) {
					iteratorClassName = iteratorClassName.substr( 0, genericBracketPosition );
				}
			}
			bool isStringIteration = ( iteratorClassName == semantic::qualname::classes::string::Name || iteratorClassName == semantic::qualname::classes::string::Qualified );
			if( isStringIteration ) {
				semantic::TypeSharedPointer charType = std::make_shared<semantic::Type>( semantic::Type::Kind::Char, semantic::qualname::classes::Char::Name );
				MIRVariableIdentifier loopVariable = this->currentFunction->allocateVariable(
					hirLoop.loopVariableName, charType, true
				);
				this->variableNameMap[hirLoop.loopVariableName] = loopVariable;
				MIRInstruction allocateChar( MIRInstructionKind::AllocateLocal );
				allocateChar.destinationVariable = loopVariable;
				allocateChar.operandType = charType;
				this->emitInstruction( allocateChar );
				semantic::TypeSharedPointer i64Type = std::make_shared<semantic::IntegerType>( 64, true ); i64Type->name = semantic::qualname::classes::i64::Name; i64Type->qualified = semantic::qualname::classes::i64::Qualified;
				MIRVariableIdentifier indexVariable = this->currentFunction->allocateVariable( "_str_index", i64Type, true );
				MIRInstruction allocateIndex( MIRInstructionKind::AllocateLocal );
				allocateIndex.destinationVariable = indexVariable;
				allocateIndex.operandType = i64Type;
				this->emitInstruction( allocateIndex );
				MIRInstruction storeZero( MIRInstructionKind::ConstantInteger );
				storeZero.integerConstantValue = 0;
				storeZero.operandType = i64Type;
				MIRVariableIdentifier zeroVar = this->currentFunction->allocateVariable( "_zero", i64Type, false );
				storeZero.destinationVariable = zeroVar;
				this->emitInstruction( storeZero );
				MIRInstruction initIndex( MIRInstructionKind::StoreVariable );
				initIndex.destinationVariable = indexVariable;
				initIndex.sourceOperands.push_back( zeroVar );
				this->emitInstruction( initIndex );
				MIRInstruction lenCall( MIRInstructionKind::CallFunction );
				lenCall.calledFunctionQualifiedName = "__builtin_strlen";
				lenCall.sourceOperands.push_back( iterableVariable );
				lenCall.operandType = i64Type;
				MIRVariableIdentifier lenVariable = this->currentFunction->allocateVariable( "_str_len", i64Type, false );
				lenCall.destinationVariable = lenVariable;
				this->emitInstruction( lenCall );
				std::shared_ptr<MIRBasicBlock> headerBlock = this->currentFunction->createBasicBlock( "str.iter.header" );
				std::shared_ptr<MIRBasicBlock> bodyBlock = this->currentFunction->createBasicBlock( "str.iter.body" );
				std::shared_ptr<MIRBasicBlock> exitBlock = this->currentFunction->createBasicBlock( "str.iter.exit" );
				MIRInstruction jumpToHeader( MIRInstructionKind::JumpUnconditional );
				jumpToHeader.trueBranchTarget = headerBlock->blockIdentifier;
				this->emitTerminator( jumpToHeader );
				this->switchToBlock( headerBlock );
				MIRInstruction loadIndex( MIRInstructionKind::LoadVariable );
				loadIndex.sourceOperands.push_back( indexVariable );
				loadIndex.operandType = i64Type;
				MIRVariableIdentifier loadedIndex = this->currentFunction->allocateVariable( "_idx", i64Type, false );
				loadIndex.destinationVariable = loadedIndex;
				this->emitInstruction( loadIndex );
				MIRInstruction cmpInstruction( MIRInstructionKind::CompareLessThan );
				cmpInstruction.sourceOperands.push_back( loadedIndex );
				cmpInstruction.sourceOperands.push_back( lenVariable );
				MIRVariableIdentifier cmpResult = this->currentFunction->allocateVariable( "_cmp", nullptr, false );
				cmpInstruction.destinationVariable = cmpResult;
				this->emitInstruction( cmpInstruction );
				MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
				branchInstruction.sourceOperands.push_back( cmpResult );
				branchInstruction.trueBranchTarget = bodyBlock->blockIdentifier;
				branchInstruction.falseBranchTarget = exitBlock->blockIdentifier;
				this->emitTerminator( branchInstruction );
				LoopContext loopContext;
				loopContext.headerBlockIdentifier = headerBlock->blockIdentifier;
				loopContext.exitBlockIdentifier = exitBlock->blockIdentifier;
				loopContext.updateBlockIdentifier = INVALID_BLOCK_IDENTIFIER;
				loopContext.deferCountAtEntry = this->deferredStatements.size();
				this->loopContextStack.push( loopContext );
				this->switchToBlock( bodyBlock );
				MIRInstruction gepInstruction( MIRInstructionKind::ComputeIndexAddress );
				gepInstruction.sourceOperands.push_back( iterableVariable );
				gepInstruction.sourceOperands.push_back( loadedIndex );
				MIRVariableIdentifier charPtr = this->currentFunction->allocateVariable( "_char_ptr", nullptr, false );
				gepInstruction.destinationVariable = charPtr;
				this->emitInstruction( gepInstruction );
				MIRInstruction loadChar( MIRInstructionKind::LoadVariable );
				loadChar.sourceOperands.push_back( charPtr );
				MIRVariableIdentifier charValue = this->currentFunction->allocateVariable( "_char_val", nullptr, false );
				loadChar.destinationVariable = charValue;
				this->emitInstruction( loadChar );
				MIRInstruction storeChar( MIRInstructionKind::StoreVariable );
				storeChar.destinationVariable = loopVariable;
				storeChar.sourceOperands.push_back( charValue );
				this->emitInstruction( storeChar );
				if( hirLoop.loopBody != nullptr ) {
					this->lowerBlock( *hirLoop.loopBody );
				}
				MIRInstruction loadIndex2( MIRInstructionKind::LoadVariable );
				loadIndex2.sourceOperands.push_back( indexVariable );
				loadIndex2.operandType = i64Type;
				MIRVariableIdentifier currentIndex = this->currentFunction->allocateVariable( "_idx2", i64Type, false );
				loadIndex2.destinationVariable = currentIndex;
				this->emitInstruction( loadIndex2 );
				MIRInstruction oneConst( MIRInstructionKind::ConstantInteger );
				oneConst.integerConstantValue = 1;
				oneConst.operandType = i64Type;
				MIRVariableIdentifier oneVar = this->currentFunction->allocateVariable( "_one", i64Type, false );
				oneConst.destinationVariable = oneVar;
				this->emitInstruction( oneConst );
				MIRInstruction addInstruction( MIRInstructionKind::AddInteger );
				addInstruction.sourceOperands.push_back( currentIndex );
				addInstruction.sourceOperands.push_back( oneVar );
				addInstruction.operandType = i64Type;
				MIRVariableIdentifier nextIndex = this->currentFunction->allocateVariable( "_next_idx", i64Type, false );
				addInstruction.destinationVariable = nextIndex;
				this->emitInstruction( addInstruction );
				MIRInstruction storeNext( MIRInstructionKind::StoreVariable );
				storeNext.destinationVariable = indexVariable;
				storeNext.sourceOperands.push_back( nextIndex );
				this->emitInstruction( storeNext );
				if( this->currentBlock->isTerminated == false ) {
					LoopContext& activeLoopContext = this->loopContextStack.top();
					for( size_t deferIndex = this->deferredStatements.size(); deferIndex > activeLoopContext.deferCountAtEntry; --deferIndex ) {
						this->lowerStatement( this->deferredStatements[deferIndex - 1] );
					}
					MIRInstruction backToHeader( MIRInstructionKind::JumpUnconditional );
					backToHeader.trueBranchTarget = headerBlock->blockIdentifier;
					this->emitTerminator( backToHeader );
				}
				this->loopContextStack.pop();
				this->switchToBlock( exitBlock );
				return;
			}
			bool isGeneratorIteration = ( 
				hirLoop.iterableExpression->resolvedType != nullptr && 
				hirLoop.iterableExpression->resolvedType->kind == semantic::Type::Kind::Generator 
			);
			if( isGeneratorIteration ) {
				std::string generatorFuncName;
				if( hirLoop.iterableExpression->nodeKind == hir::HIRNodeKind::FunctionCall ) {
					hir::HIRFunctionCall& genCall = static_cast<hir::HIRFunctionCall&>( *hirLoop.iterableExpression );
					if( genCall.calleeExpression != nullptr &&
						genCall.calleeExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
						hir::HIRIdentifier& genIdent = static_cast<hir::HIRIdentifier&>( *genCall.calleeExpression );
						generatorFuncName = genIdent.identifierName;
					}
					else if( genCall.calleeExpression != nullptr &&
						genCall.calleeExpression->nodeKind == hir::HIRNodeKind::MethodCall ) {
						hir::HIRMethodCall& calleeMethodCall = static_cast<hir::HIRMethodCall&>( *genCall.calleeExpression );
						generatorFuncName = this->resolveMethodGeneratorBaseName( calleeMethodCall );
					}
				}
				else if( hirLoop.iterableExpression->nodeKind == hir::HIRNodeKind::MethodCall ) {
					hir::HIRMethodCall& methodCall = static_cast<hir::HIRMethodCall&>( *hirLoop.iterableExpression );
					generatorFuncName = this->resolveMethodGeneratorBaseName( methodCall );
				}
				bool genHasDualVariable = hirLoop.loopVariableName2.empty() == false;
				semantic::TypeSharedPointer yieldType = nullptr;
				if( genHasDualVariable ) {
					semantic::GeneratorType* genType = static_cast<semantic::GeneratorType*>(
						hirLoop.iterableExpression->resolvedType.get()
					);
					yieldType = genType->yieldType;
				}
				if( yieldType == nullptr ) {
					yieldType = hirLoop.loopVariableType;
				}
				if( yieldType == nullptr ) {
					semantic::GeneratorType* genType = static_cast<semantic::GeneratorType*>(
						hirLoop.iterableExpression->resolvedType.get()
					);
					yieldType = genType->yieldType;
				}
				semantic::TypeSharedPointer loopVarType1 = hirLoop.loopVariableType;
				semantic::TypeSharedPointer loopVarType2 = hirLoop.loopVariableType2;
				if( genHasDualVariable ) {
					if( loopVarType1 == nullptr ) {
						loopVarType1 = yieldType;
					}
					if( loopVarType2 == nullptr ) {
						loopVarType2 = loopVarType1;
					}
				}
				MIRVariableIdentifier loopVariable = this->currentFunction->allocateVariable(
					hirLoop.loopVariableName, genHasDualVariable ? loopVarType1 : yieldType, true
				);
				this->variableNameMap[hirLoop.loopVariableName] = loopVariable;
				MIRInstruction allocateLoop( MIRInstructionKind::AllocateLocal );
				allocateLoop.destinationVariable = loopVariable;
				allocateLoop.operandType = genHasDualVariable ? loopVarType1 : yieldType;
				allocateLoop.sourceLocation = hirLoop.sourceLocation;
				this->emitInstruction( allocateLoop );
				MIRVariableIdentifier loopVariable2 = INVALID_VARIABLE_IDENTIFIER;
				if( genHasDualVariable ) {
					loopVariable2 = this->currentFunction->allocateVariable(
						hirLoop.loopVariableName2, loopVarType2, true
					);
					this->variableNameMap[hirLoop.loopVariableName2] = loopVariable2;
					MIRInstruction allocateLoop2( MIRInstructionKind::AllocateLocal );
					allocateLoop2.destinationVariable = loopVariable2;
					allocateLoop2.operandType = loopVarType2;
					allocateLoop2.sourceLocation = hirLoop.sourceLocation;
					this->emitInstruction( allocateLoop2 );
				}
				std::shared_ptr<MIRBasicBlock> headerBlock = this->currentFunction->createBasicBlock( "gen.header" );
				std::shared_ptr<MIRBasicBlock> bodyBlock = this->currentFunction->createBasicBlock( "gen.body" );
				std::shared_ptr<MIRBasicBlock> exitBlock = this->currentFunction->createBasicBlock( "gen.exit" );
				MIRInstruction jumpToHeader( MIRInstructionKind::JumpUnconditional );
				jumpToHeader.trueBranchTarget = headerBlock->blockIdentifier;
				this->emitTerminator( jumpToHeader );
				this->switchToBlock( headerBlock );
				MIRInstruction hasCall( MIRInstructionKind::CallFunction );
				hasCall.calledFunctionQualifiedName = generatorFuncName + ".__gen_has";
				hasCall.sourceOperands.push_back( iterableVariable );
				MIRVariableIdentifier hasResult = this->currentFunction->allocateVariable( "_gen_has", nullptr, false );
				hasCall.destinationVariable = hasResult;
				this->emitInstruction( hasCall );
				MIRInstruction branchInstr( MIRInstructionKind::BranchConditional );
				branchInstr.sourceOperands.push_back( hasResult );
				branchInstr.trueBranchTarget = bodyBlock->blockIdentifier;
				branchInstr.falseBranchTarget = exitBlock->blockIdentifier;
				this->emitTerminator( branchInstr );
				LoopContext loopContext;
				loopContext.headerBlockIdentifier = headerBlock->blockIdentifier;
				loopContext.exitBlockIdentifier = exitBlock->blockIdentifier;
				loopContext.updateBlockIdentifier = INVALID_BLOCK_IDENTIFIER;
				loopContext.deferCountAtEntry = this->deferredStatements.size();
				this->loopContextStack.push( loopContext );
				this->switchToBlock( bodyBlock );
				MIRInstruction nextCall( MIRInstructionKind::CallFunction );
				nextCall.calledFunctionQualifiedName = generatorFuncName + ".__gen_next";
				nextCall.sourceOperands.push_back( iterableVariable );
				nextCall.operandType = yieldType;
				MIRVariableIdentifier nextResult = this->currentFunction->allocateVariable( "_gen_next", yieldType, false );
				nextCall.destinationVariable = nextResult;
				this->emitInstruction( nextCall );
				if( genHasDualVariable ) {
					MIRInstruction keyGep( MIRInstructionKind::ComputeFieldAddress );
					keyGep.sourceOperands.push_back( nextResult );
					keyGep.fieldAccessName = semantic::qualname::fields::Key;
					keyGep.fieldLayoutIndex = 0;
					keyGep.operandType = loopVarType1;
					keyGep.sourceLocation = hirLoop.sourceLocation;
					MIRVariableIdentifier keyFieldPtr = this->currentFunction->allocateVariable( "_pair_key_ptr", loopVarType1, false );
					keyGep.destinationVariable = keyFieldPtr;
					this->emitInstruction( keyGep );
					MIRInstruction loadKey( MIRInstructionKind::LoadVariable );
					loadKey.sourceOperands.push_back( keyFieldPtr );
					loadKey.operandType = loopVarType1;
					MIRVariableIdentifier keyValue = this->currentFunction->allocateVariable( "_pair_key", loopVarType1, false );
					loadKey.destinationVariable = keyValue;
					this->emitInstruction( loadKey );
					MIRInstruction storeKey( MIRInstructionKind::StoreVariable );
					storeKey.destinationVariable = loopVariable;
					storeKey.sourceOperands.push_back( keyValue );
					this->emitInstruction( storeKey );
					MIRInstruction valueGep( MIRInstructionKind::ComputeFieldAddress );
					valueGep.sourceOperands.push_back( nextResult );
					valueGep.fieldAccessName = semantic::qualname::fields::Value;
					valueGep.fieldLayoutIndex = 1;
					valueGep.operandType = loopVarType2;
					valueGep.sourceLocation = hirLoop.sourceLocation;
					MIRVariableIdentifier valueFieldPtr = this->currentFunction->allocateVariable( "_pair_val_ptr", loopVarType2, false );
					valueGep.destinationVariable = valueFieldPtr;
					this->emitInstruction( valueGep );
					MIRInstruction loadValue( MIRInstructionKind::LoadVariable );
					loadValue.sourceOperands.push_back( valueFieldPtr );
					loadValue.operandType = loopVarType2;
					MIRVariableIdentifier valueResult = this->currentFunction->allocateVariable( "_pair_val", loopVarType2, false );
					loadValue.destinationVariable = valueResult;
					this->emitInstruction( loadValue );
					MIRInstruction storeValue( MIRInstructionKind::StoreVariable );
					storeValue.destinationVariable = loopVariable2;
					storeValue.sourceOperands.push_back( valueResult );
					this->emitInstruction( storeValue );
				}
				else {
					MIRInstruction storeVal( MIRInstructionKind::StoreVariable );
					storeVal.destinationVariable = loopVariable;
					storeVal.sourceOperands.push_back( nextResult );
					this->emitInstruction( storeVal );
				}
				if( hirLoop.loopBody != nullptr ) {
					this->lowerBlock( *hirLoop.loopBody );
				}
				if( this->currentBlock->isTerminated == false ) {
					LoopContext& activeLoopContext = this->loopContextStack.top();
					for( size_t deferIndex = this->deferredStatements.size(); deferIndex > activeLoopContext.deferCountAtEntry; --deferIndex ) {
						this->lowerStatement( this->deferredStatements[deferIndex - 1] );
					}
					MIRInstruction backToHeader( MIRInstructionKind::JumpUnconditional );
					backToHeader.trueBranchTarget = headerBlock->blockIdentifier;
					this->emitTerminator( backToHeader );
				}
				this->loopContextStack.pop();
				this->switchToBlock( exitBlock );
				return;
			}
			bool hasDualVariable = hirLoop.loopVariableName2.empty() == false;
			semantic::TypeSharedPointer loopVariableType = hirLoop.loopVariableType;
			if( loopVariableType == nullptr && hirLoop.iterableExpression->resolvedType != nullptr ) {
				loopVariableType = hirLoop.iterableExpression->resolvedType;
			}
			semantic::TypeSharedPointer iterableResolvedType = hirLoop.iterableExpression->resolvedType;
			if( iterableResolvedType == nullptr ||
				( iterableResolvedType->kind != semantic::Type::Kind::Class &&
				  iterableResolvedType->kind != semantic::Type::Kind::Interface ) ) {
				return;
			}
			MIRVariableIdentifier iteratorVariable = iterableVariable;
			std::string iteratorMethodClassName = iteratorClassName;
			semantic::TypeSharedPointer iteratorSemaType = iterableResolvedType;
			if( iterableResolvedType->kind == semantic::Type::Kind::Interface ) {
				semantic::InterfaceTypeSharedPointer iterableInterfaceType = std::static_pointer_cast<semantic::InterfaceType>( iterableResolvedType );
				semantic::MethodInfo* iteratorMethodInfo = iterableInterfaceType->findMethod( semantic::qualname::interfaces::iterable::methods::Iterator );
				if( iteratorMethodInfo != nullptr ) {
					semantic::TypeSharedPointer iteratorReturnType = nullptr;
					if( iteratorMethodInfo->type != nullptr && iteratorMethodInfo->type->kind == semantic::Type::Kind::Function ) {
						iteratorReturnType = std::static_pointer_cast<semantic::FunctionType>( iteratorMethodInfo->type )->returnType;
					}
					MIRVariableIdentifier iteratorResult = this->currentFunction->allocateVariable( "_iterator_obj", iteratorReturnType, true );
					MIRInstruction allocIterator( MIRInstructionKind::AllocateLocal );
					allocIterator.destinationVariable = iteratorResult;
					allocIterator.operandType = iteratorReturnType;
					this->emitInstruction( allocIterator );
					MIRInstruction iteratorCall( MIRInstructionKind::CallFunction );
					iteratorCall.calledFunctionQualifiedName = iteratorClassName + ".iterator";
					iteratorCall.sourceOperands.push_back( iterableVariable );
					iteratorCall.operandType = iteratorReturnType;
					MIRVariableIdentifier iteratorCallResult = this->currentFunction->allocateVariable( "_iterator_call", iteratorReturnType, false );
					iteratorCall.destinationVariable = iteratorCallResult;
					this->emitInstruction( iteratorCall );
					MIRInstruction storeIterator( MIRInstructionKind::StoreVariable );
					storeIterator.destinationVariable = iteratorResult;
					storeIterator.sourceOperands.push_back( iteratorCallResult );
					this->emitInstruction( storeIterator );
					iteratorVariable = iteratorResult;
					if( iteratorReturnType != nullptr ) {
						iteratorSemaType = iteratorReturnType;
						std::string iterRetName = iteratorReturnType->name;
						size_t iterRetGenBracket = iterRetName.find( '<' );
						if( iterRetGenBracket != std::string::npos ) {
							iterRetName = iterRetName.substr( 0, iterRetGenBracket );
						}
						iteratorMethodClassName = iterRetName;
					}
				}
				else {
					semantic::MethodInfo* hasMethodInfo = iterableInterfaceType->findMethod( semantic::qualname::interfaces::iterator::methods::Has );
					semantic::MethodInfo* nextMethodInfo = iterableInterfaceType->findMethod( semantic::qualname::interfaces::iterator::methods::Next );
					if( hasMethodInfo == nullptr || nextMethodInfo == nullptr ) {
						return;
					}
				}
			}
			else {
				semantic::ClassTypeSharedPointer iterableClassType = std::static_pointer_cast<semantic::ClassType>( iterableResolvedType );
				if( iterableClassType->implementsInterface( semantic::qualname::Iterator ) ) {
					iteratorVariable = iterableVariable;
					iteratorMethodClassName = iteratorClassName;
					iteratorSemaType = iterableResolvedType;
				}
				else if( iterableClassType->implementsInterface( semantic::qualname::Iterable ) ) {
					semantic::MethodInfo* iteratorMethodInfo = iterableClassType->findMethod( semantic::qualname::interfaces::iterable::methods::Iterator );
					if( iteratorMethodInfo == nullptr ) {
						return;
					}
					semantic::TypeSharedPointer iteratorReturnType = nullptr;
					if( iteratorMethodInfo->type != nullptr && iteratorMethodInfo->type->kind == semantic::Type::Kind::Function ) {
						iteratorReturnType = std::static_pointer_cast<semantic::FunctionType>( iteratorMethodInfo->type )->returnType;
					}
					MIRVariableIdentifier iteratorResult = this->currentFunction->allocateVariable( "_iterator_obj", iteratorReturnType, true );
					MIRInstruction allocIterator( MIRInstructionKind::AllocateLocal );
					allocIterator.destinationVariable = iteratorResult;
					allocIterator.operandType = iteratorReturnType;
					this->emitInstruction( allocIterator );
					MIRInstruction iteratorCall( MIRInstructionKind::CallFunction );
					iteratorCall.calledFunctionQualifiedName = iteratorClassName + ".iterator";
					iteratorCall.sourceOperands.push_back( iterableVariable );
					iteratorCall.operandType = iteratorReturnType;
					MIRVariableIdentifier iteratorCallResult = this->currentFunction->allocateVariable( "_iterator_call", iteratorReturnType, false );
					iteratorCall.destinationVariable = iteratorCallResult;
					this->emitInstruction( iteratorCall );
					MIRInstruction storeIterator( MIRInstructionKind::StoreVariable );
					storeIterator.destinationVariable = iteratorResult;
					storeIterator.sourceOperands.push_back( iteratorCallResult );
					this->emitInstruction( storeIterator );
					iteratorVariable = iteratorResult;
					if( iteratorReturnType != nullptr ) {
						iteratorSemaType = iteratorReturnType;
						std::string iterRetName = iteratorReturnType->name;
						size_t iterRetGenBracket = iterRetName.find( '<' );
						if( iterRetGenBracket != std::string::npos ) {
							iterRetName = iterRetName.substr( 0, iterRetGenBracket );
						}
						iteratorMethodClassName = iterRetName;
					}
				}
				else {
					return;
				}
			}
			semantic::TypeSharedPointer nextReturnType = loopVariableType;
			if( hasDualVariable || nextReturnType == nullptr ) {
				semantic::MethodInfo* nextMethodInfo = nullptr;
				if( iteratorSemaType->kind == semantic::Type::Kind::Class ) {
					nextMethodInfo = std::static_pointer_cast<semantic::ClassType>( iteratorSemaType )->findMethod( semantic::qualname::interfaces::iterator::methods::Next );
				}
				else if( iteratorSemaType->kind == semantic::Type::Kind::Interface ) {
					nextMethodInfo = std::static_pointer_cast<semantic::InterfaceType>( iteratorSemaType )->findMethod( semantic::qualname::interfaces::iterator::methods::Next );
				}
				if( nextMethodInfo != nullptr && nextMethodInfo->type != nullptr && nextMethodInfo->type->kind == semantic::Type::Kind::Function ) {
					nextReturnType = std::static_pointer_cast<semantic::FunctionType>( nextMethodInfo->type )->returnType;
				}
			}
			if( hasDualVariable && nextReturnType != nullptr && nextReturnType->kind != semantic::Type::Kind::Struct ) {
				semantic::TypeSharedPointer pairLookup = this->typeRegistry->lookupType( semantic::qualname::classes::pair::Name );
				if( pairLookup == nullptr ) {
					pairLookup = this->typeRegistry->lookupType( semantic::qualname::Pair );
				}
				if( pairLookup != nullptr && pairLookup->kind == semantic::Type::Kind::Struct ) {
					semantic::StructTypeSharedPointer pairBase = std::static_pointer_cast<semantic::StructType>( pairLookup );
					semantic::StructTypeSharedPointer resolvedPair = std::make_shared<semantic::StructType>( *pairBase );
					semantic::TypeSharedPointer loopVarType2 = hirLoop.loopVariableType2;
					if( loopVarType2 == nullptr ) {
						loopVarType2 = loopVariableType;
					}
					resolvedPair->typeSubstitutions[semantic::qualname::typeparams::K] = loopVariableType;
					resolvedPair->typeSubstitutions[semantic::qualname::typeparams::V] = loopVarType2;
					nextReturnType = resolvedPair;
				}
			}
			if( hasDualVariable && nextReturnType != nullptr && nextReturnType->kind == semantic::Type::Kind::Struct ) {
				semantic::StructTypeSharedPointer pairStructType = std::static_pointer_cast<semantic::StructType>( nextReturnType );
				if( pairStructType->fields.size() >= 2 ) {
					std::unordered_map<std::string, semantic::TypeSharedPointer> resolveMap;
					resolveMap = pairStructType->typeSubstitutions;
					if( resolveMap.empty() && iteratorSemaType != nullptr && iteratorSemaType->kind == semantic::Type::Kind::Class ) {
						semantic::ClassTypeSharedPointer iterClassForSubs = std::static_pointer_cast<semantic::ClassType>( iteratorSemaType );
						resolveMap = iterClassForSubs->typeSubstitutions;
					}
					std::string pairLayoutName = pairStructType->name;
					TypeLayoutDescriptor pairLayout;
					int pairFieldIndex = 0;
					for( const semantic::FieldInfo& pairField : pairStructType->fields ) {
						pairLayout.fieldByteOffsets.push_back( pairFieldIndex * 8 );
						pairLayout.fieldNames.push_back( pairField.name );
						semantic::TypeSharedPointer resolvedFieldType = pairField.type;
						if( resolvedFieldType != nullptr && resolvedFieldType->kind == semantic::Type::Kind::GenericParameter ) {
							std::unordered_map<std::string, semantic::TypeSharedPointer>::iterator substitution = resolveMap.find( resolvedFieldType->name );
							if( substitution != resolveMap.end() ) {
								resolvedFieldType = substitution->second;
							}
						}
						pairLayout.fieldTypes.push_back( resolvedFieldType );
						pairFieldIndex++;
					}
					pairLayout.typeSizeInBytes = pairFieldIndex * 8;
					pairLayout.typeAlignmentInBytes = 8;
					this->currentModule->typeLayoutTable[pairLayoutName] = std::move( pairLayout );
				}
			}
			MIRVariableIdentifier loopVariable = this->currentFunction->allocateVariable( hirLoop.loopVariableName, loopVariableType, true );
			this->variableNameMap[hirLoop.loopVariableName] = loopVariable;
			MIRInstruction allocateInstruction( MIRInstructionKind::AllocateLocal );
			allocateInstruction.destinationVariable = loopVariable;
			allocateInstruction.operandType = loopVariableType;
			allocateInstruction.sourceLocation = hirLoop.sourceLocation;
			this->emitInstruction( allocateInstruction );
			MIRVariableIdentifier loopVariable2 = INVALID_VARIABLE_IDENTIFIER;
			if( hasDualVariable ) {
				semantic::TypeSharedPointer loopVariableType2 = hirLoop.loopVariableType2;
				if( loopVariableType2 == nullptr ) {
					loopVariableType2 = loopVariableType;
				}
				loopVariable2 = this->currentFunction->allocateVariable(
					hirLoop.loopVariableName2, loopVariableType2, true
				);
				this->variableNameMap[hirLoop.loopVariableName2] = loopVariable2;
				MIRInstruction allocateInstruction2( MIRInstructionKind::AllocateLocal );
				allocateInstruction2.destinationVariable = loopVariable2;
				allocateInstruction2.operandType = loopVariableType2;
				allocateInstruction2.sourceLocation = hirLoop.sourceLocation;
				this->emitInstruction( allocateInstruction2 );
			}
			std::shared_ptr<MIRBasicBlock> headerBlock = this->currentFunction->createBasicBlock( "iter.header" );
			std::shared_ptr<MIRBasicBlock> bodyBlock = this->currentFunction->createBasicBlock( "iter.body" );
			std::shared_ptr<MIRBasicBlock> exitBlock = this->currentFunction->createBasicBlock( "iter.exit" );
			MIRInstruction jumpToHeader( MIRInstructionKind::JumpUnconditional );
			jumpToHeader.trueBranchTarget = headerBlock->blockIdentifier;
			this->emitTerminator( jumpToHeader );
			this->switchToBlock( headerBlock );
			semantic::TypeSharedPointer booleanType = std::make_shared<semantic::Type>( semantic::Type::Kind::Bool, semantic::qualname::classes::boolean::Name );
			MIRInstruction hasCall( MIRInstructionKind::CallFunction );
			hasCall.calledFunctionQualifiedName = iteratorMethodClassName + ".has";
			hasCall.sourceOperands.push_back( iteratorVariable );
			hasCall.operandType = booleanType;
			MIRVariableIdentifier hasResult = this->currentFunction->allocateVariable( "_iter_has", booleanType, false );
			hasCall.destinationVariable = hasResult;
			this->emitInstruction( hasCall );
			MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
			branchInstruction.sourceOperands.push_back( hasResult );
			branchInstruction.trueBranchTarget = bodyBlock->blockIdentifier;
			branchInstruction.falseBranchTarget = exitBlock->blockIdentifier;
			this->emitTerminator( branchInstruction );
			LoopContext loopContext;
			loopContext.headerBlockIdentifier = headerBlock->blockIdentifier;
			loopContext.exitBlockIdentifier = exitBlock->blockIdentifier;
			loopContext.updateBlockIdentifier = INVALID_BLOCK_IDENTIFIER;
			loopContext.deferCountAtEntry = this->deferredStatements.size();
			this->loopContextStack.push( loopContext );
			this->switchToBlock( bodyBlock );
			MIRInstruction nextCall( MIRInstructionKind::CallFunction );
			nextCall.calledFunctionQualifiedName = iteratorMethodClassName + ".next";
			nextCall.sourceOperands.push_back( iteratorVariable );
			nextCall.operandType = nextReturnType;
			MIRVariableIdentifier nextResult = this->currentFunction->allocateVariable( "_iter_next", nextReturnType, false );
			nextCall.destinationVariable = nextResult;
			this->emitInstruction( nextCall );
			if( hasDualVariable ) {
				MIRInstruction keyGep( MIRInstructionKind::ComputeFieldAddress );
				keyGep.sourceOperands.push_back( nextResult );
				keyGep.fieldAccessName = semantic::qualname::fields::Key;
				keyGep.fieldLayoutIndex = 0;
				keyGep.operandType = loopVariableType;
				keyGep.sourceLocation = hirLoop.sourceLocation;
				MIRVariableIdentifier keyFieldPtr = this->currentFunction->allocateVariable( "_pair_key_ptr", loopVariableType, false );
				keyGep.destinationVariable = keyFieldPtr;
				this->emitInstruction( keyGep );
				MIRInstruction loadKey( MIRInstructionKind::LoadVariable );
				loadKey.sourceOperands.push_back( keyFieldPtr );
				loadKey.operandType = loopVariableType;
				MIRVariableIdentifier keyValue = this->currentFunction->allocateVariable( "_pair_key", loopVariableType, false );
				loadKey.destinationVariable = keyValue;
				this->emitInstruction( loadKey );
				MIRInstruction storeKey( MIRInstructionKind::StoreVariable );
				storeKey.destinationVariable = loopVariable;
				storeKey.sourceOperands.push_back( keyValue );
				this->emitInstruction( storeKey );
				semantic::TypeSharedPointer loopVariableType2 = hirLoop.loopVariableType2;
				if( loopVariableType2 == nullptr ) {
					loopVariableType2 = loopVariableType;
				}
				MIRInstruction valueGep( MIRInstructionKind::ComputeFieldAddress );
				valueGep.sourceOperands.push_back( nextResult );
				valueGep.fieldAccessName = semantic::qualname::fields::Value;
				valueGep.fieldLayoutIndex = 1;
				valueGep.operandType = loopVariableType2;
				valueGep.sourceLocation = hirLoop.sourceLocation;
				MIRVariableIdentifier valueFieldPtr = this->currentFunction->allocateVariable( "_pair_val_ptr", loopVariableType2, false );
				valueGep.destinationVariable = valueFieldPtr;
				this->emitInstruction( valueGep );
				MIRInstruction loadValue( MIRInstructionKind::LoadVariable );
				loadValue.sourceOperands.push_back( valueFieldPtr );
				loadValue.operandType = loopVariableType2;
				MIRVariableIdentifier valueResult = this->currentFunction->allocateVariable( "_pair_val", loopVariableType2, false );
				loadValue.destinationVariable = valueResult;
				this->emitInstruction( loadValue );
				MIRInstruction storeValue( MIRInstructionKind::StoreVariable );
				storeValue.destinationVariable = loopVariable2;
				storeValue.sourceOperands.push_back( valueResult );
				this->emitInstruction( storeValue );
			}
			else {
				MIRInstruction storeNext( MIRInstructionKind::StoreVariable );
				storeNext.destinationVariable = loopVariable;
				storeNext.sourceOperands.push_back( nextResult );
				this->emitInstruction( storeNext );
			}
			if( hirLoop.loopBody != nullptr ) {
				this->lowerBlock( *hirLoop.loopBody );
			}
			if( this->currentBlock->isTerminated == false ) {
				LoopContext& activeLoopContext = this->loopContextStack.top();
				for( size_t deferIndex = this->deferredStatements.size(); deferIndex > activeLoopContext.deferCountAtEntry; --deferIndex ) {
					this->lowerStatement( this->deferredStatements[deferIndex - 1] );
				}
				MIRInstruction jumpBack( MIRInstructionKind::JumpUnconditional );
				jumpBack.trueBranchTarget = headerBlock->blockIdentifier;
				this->emitTerminator( jumpBack );
			}
			this->loopContextStack.pop();
			this->switchToBlock( exitBlock );
			return;
		}
		std::shared_ptr<MIRBasicBlock> headerBlock = this->currentFunction->createBasicBlock( "loop.header" );
		std::shared_ptr<MIRBasicBlock> bodyBlock = this->currentFunction->createBasicBlock( "loop.body" );
		std::shared_ptr<MIRBasicBlock> exitBlock = this->currentFunction->createBasicBlock( "loop.exit" );
		std::shared_ptr<MIRBasicBlock> updateBlock = nullptr;
		if( hirLoop.loopUpdate != nullptr ) {
			updateBlock = this->currentFunction->createBasicBlock( "loop.update" );
		}
		if( hirLoop.loopVariableName.empty() == false && hirLoop.loopInitializer != nullptr ) {
			semantic::TypeSharedPointer loopVariableType = hirLoop.loopVariableType;
			if( loopVariableType == nullptr && hirLoop.loopInitializer->resolvedType != nullptr ) {
				loopVariableType = hirLoop.loopInitializer->resolvedType;
			}
			MIRVariableIdentifier loopVariable = this->currentFunction->allocateVariable( hirLoop.loopVariableName, loopVariableType, true );
			this->variableNameMap[hirLoop.loopVariableName] = loopVariable;
			MIRInstruction allocateInstruction( MIRInstructionKind::AllocateLocal );
			allocateInstruction.destinationVariable = loopVariable;
			allocateInstruction.operandType = loopVariableType;
			allocateInstruction.sourceLocation = hirLoop.sourceLocation;
			this->emitInstruction( allocateInstruction );
			MIRVariableIdentifier initValue = this->lowerExpression( hirLoop.loopInitializer );
			MIRInstruction storeInit( MIRInstructionKind::StoreVariable );
			storeInit.destinationVariable = loopVariable;
			storeInit.sourceOperands.push_back( initValue );
			this->emitInstruction( storeInit );
		}
		else if( hirLoop.loopInitializer != nullptr ) {
			this->lowerExpression( hirLoop.loopInitializer );
		}
		MIRInstruction jumpToHeader( MIRInstructionKind::JumpUnconditional );
		jumpToHeader.trueBranchTarget = headerBlock->blockIdentifier;
		this->emitTerminator( jumpToHeader );
		this->switchToBlock( headerBlock );
		if( hirLoop.loopCondition != nullptr ) {
			MIRVariableIdentifier conditionVariable = this->lowerExpression( hirLoop.loopCondition );
			MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
			branchInstruction.sourceOperands.push_back( conditionVariable );
			branchInstruction.trueBranchTarget = bodyBlock->blockIdentifier;
			branchInstruction.falseBranchTarget = exitBlock->blockIdentifier;
			branchInstruction.sourceLocation = hirLoop.sourceLocation;
			this->emitTerminator( branchInstruction );
		}
		else {
			MIRInstruction jumpToBody( MIRInstructionKind::JumpUnconditional );
			jumpToBody.trueBranchTarget = bodyBlock->blockIdentifier;
			this->emitTerminator( jumpToBody );
		}
		LoopContext loopContext;
		loopContext.headerBlockIdentifier = headerBlock->blockIdentifier;
		loopContext.exitBlockIdentifier = exitBlock->blockIdentifier;
		loopContext.updateBlockIdentifier = ( updateBlock != nullptr ) ? updateBlock->blockIdentifier : INVALID_BLOCK_IDENTIFIER;
		loopContext.deferCountAtEntry = this->deferredStatements.size();
		this->loopContextStack.push( loopContext );
		this->switchToBlock( bodyBlock );
		if( hirLoop.loopBody != nullptr ) {
			this->lowerBlock( *hirLoop.loopBody );
		}
		if( this->currentBlock->isTerminated == false ) {
			for( size_t deferIndex = this->deferredStatements.size(); deferIndex > loopContext.deferCountAtEntry; --deferIndex ) {
				this->lowerStatement( this->deferredStatements[deferIndex - 1] );
			}
			MIRBlockIdentifier backEdgeTarget = ( updateBlock != nullptr ) ? updateBlock->blockIdentifier : headerBlock->blockIdentifier;
			MIRInstruction jumpBack( MIRInstructionKind::JumpUnconditional );
			jumpBack.trueBranchTarget = backEdgeTarget;
			this->emitTerminator( jumpBack );
		}
		if( updateBlock != nullptr ) {
			this->switchToBlock( updateBlock );
			if( hirLoop.loopUpdate != nullptr ) {
				this->lowerStatement( hirLoop.loopUpdate );
			}
			if( this->currentBlock->isTerminated == false ) {
				MIRInstruction jumpToHeaderFromUpdate( MIRInstructionKind::JumpUnconditional );
				jumpToHeaderFromUpdate.trueBranchTarget = headerBlock->blockIdentifier;
				this->emitTerminator( jumpToHeaderFromUpdate );
			}
		}
		this->loopContextStack.pop();
		this->switchToBlock( exitBlock );
	}
	
	void MIRLowering::lowerMatch( hir::HIRMatch& hirMatch ) {
		MIRVariableIdentifier subjectVariable = this->lowerExpression( hirMatch.matchSubject );
		std::shared_ptr<MIRBasicBlock> mergeBlock = this->currentFunction->createBasicBlock( "match.merge" );
		std::vector<std::shared_ptr<MIRBasicBlock>> armBlocks;
		for( size_t armIndex = 0; armIndex < hirMatch.matchArms.size(); armIndex++ ) {
			std::shared_ptr<MIRBasicBlock> armBlock = this->currentFunction->createBasicBlock(
				fmt::format( "match.arm.{}", armIndex )
			);
			armBlocks.push_back( armBlock );
		}
		bool canUseSwitch = true;
		std::vector<int64_t> armPatternValues( hirMatch.matchArms.size(), 0 );
		int64_t defaultArmIndex = -1;
		for( size_t armIndex = 0; armIndex < hirMatch.matchArms.size(); armIndex++ ) {
			hir::HIRMatchArm& arm = hirMatch.matchArms[armIndex];
			if( arm.armPattern == nullptr ) {
				defaultArmIndex = static_cast<int64_t>( armIndex );
				continue;
			}
			if( arm.armPattern->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
				hir::HIRIntegerLiteral& intLit = static_cast<hir::HIRIntegerLiteral&>( *arm.armPattern );
				armPatternValues[armIndex] = intLit.integerValue;
			}
			else if( arm.armPattern->nodeKind == hir::HIRNodeKind::FieldAccess ) {
				hir::HIRFieldAccess& fieldAccess = static_cast<hir::HIRFieldAccess&>( *arm.armPattern );
				if( fieldAccess.objectExpression != nullptr && fieldAccess.objectExpression->resolvedType != nullptr ) {
					semantic::EnumTypeSharedPointer enumType = std::dynamic_pointer_cast<semantic::EnumType>(
						fieldAccess.objectExpression->resolvedType
					);
					if( enumType != nullptr ) {
						semantic::EnumVariantInfo* variantInfo = enumType->findVariant( fieldAccess.fieldName );
						if( variantInfo != nullptr ) {
							int64_t variantValue = variantInfo->discriminant;
							if( enumType->astDeclaration != nullptr ) {
								for( size_t vi = 0; vi < enumType->astDeclaration->variants.size(); vi++ ) {
									ast::nodes::EnumVariantSharedPointer& astVariant = enumType->astDeclaration->variants[vi];
									if( astVariant->name == fieldAccess.fieldName && astVariant->backedValue != nullptr ) {
										if( astVariant->backedValue->kind == ast::Node::Kind::IntegerLiteral ) {
											ast::nodes::IntegerLiteralExpression& intLit = static_cast<ast::nodes::IntegerLiteralExpression&>( *astVariant->backedValue );
											variantValue = intLit.value;
										}
										break;
									}
								}
							}
							armPatternValues[armIndex] = variantValue;
						}
						else {
							canUseSwitch = false;
						}
					}
					else {
						canUseSwitch = false;
					}
				}
				else {
					canUseSwitch = false;
				}
			}
			else {
				canUseSwitch = false;
			}
		}
		if( canUseSwitch ) {
			MIRInstruction switchInstruction( MIRInstructionKind::SwitchBranch );
			switchInstruction.sourceOperands.push_back( subjectVariable );
			switchInstruction.defaultSwitchTarget = ( defaultArmIndex >= 0 ) ? armBlocks[defaultArmIndex]->blockIdentifier : mergeBlock->blockIdentifier;
			switchInstruction.sourceLocation = hirMatch.sourceLocation;
			for( size_t armIndex = 0; armIndex < hirMatch.matchArms.size(); armIndex++ ) {
				if( static_cast<int64_t>( armIndex ) == defaultArmIndex ) {
					continue;
				}
				switchInstruction.switchBranchTargets.push_back(
					{ armPatternValues[armIndex], armBlocks[armIndex]->blockIdentifier }
				);
			}
			this->emitTerminator( switchInstruction );
		}
		else {
			for( size_t armIndex = 0; armIndex < hirMatch.matchArms.size(); armIndex++ ) {
				hir::HIRMatchArm& arm = hirMatch.matchArms[armIndex];
				if( arm.armPattern == nullptr ) {
					defaultArmIndex = static_cast<int64_t>( armIndex );
					MIRInstruction jumpToArm( MIRInstructionKind::JumpUnconditional );
					jumpToArm.trueBranchTarget = armBlocks[armIndex]->blockIdentifier;
					this->emitTerminator( jumpToArm );
					break;
				}
				MIRVariableIdentifier patternVar = this->lowerExpression( arm.armPattern );
				MIRInstruction compareInstr( MIRInstructionKind::CompareEqual );
				MIRVariableIdentifier cmpResult = this->currentFunction->allocateVariable( "_match_cmp", nullptr, false );
				compareInstr.destinationVariable = cmpResult;
				compareInstr.sourceOperands.push_back( subjectVariable );
				compareInstr.sourceOperands.push_back( patternVar );
				this->emitInstruction( compareInstr );
				std::shared_ptr<MIRBasicBlock> nextBlock = this->currentFunction->createBasicBlock(
					fmt::format( "match.next.{}", armIndex )
				);
				MIRInstruction branchInstr( MIRInstructionKind::BranchConditional );
				branchInstr.sourceOperands.push_back( cmpResult );
				branchInstr.trueBranchTarget = armBlocks[armIndex]->blockIdentifier;
				branchInstr.falseBranchTarget = nextBlock->blockIdentifier;
				this->emitTerminator( branchInstr );
				this->switchToBlock( nextBlock );
			}
			if( this->currentBlock->isTerminated == false ) {
				MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
				jumpToMerge.trueBranchTarget = ( defaultArmIndex >= 0 ) ? armBlocks[defaultArmIndex]->blockIdentifier : mergeBlock->blockIdentifier;
				this->emitTerminator( jumpToMerge );
			}
		}
		for( size_t armIndex = 0; armIndex < hirMatch.matchArms.size(); armIndex++ ) {
			this->switchToBlock( armBlocks[armIndex] );
			hir::HIRMatchArm& arm = hirMatch.matchArms[armIndex];
			if( arm.armBody != nullptr ) {
				this->lowerBlock( *arm.armBody );
			}
			if( this->currentBlock->isTerminated == false ) {
				MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
				jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
				this->emitTerminator( jumpToMerge );
			}
		}
		this->switchToBlock( mergeBlock );
	}
	
	void MIRLowering::lowerSwitch( hir::HIRSwitch& hirSwitch ) {
		MIRVariableIdentifier subjectVariable = this->lowerExpression( hirSwitch.switchSubject );
		std::shared_ptr<MIRBasicBlock> mergeBlock = this->currentFunction->createBasicBlock( "switch.merge" );
		std::vector<std::shared_ptr<MIRBasicBlock>> caseBlocks;
		for( size_t caseIndex = 0; caseIndex < hirSwitch.switchCases.size(); caseIndex++ ) {
			caseBlocks.push_back(
				this->currentFunction->createBasicBlock( fmt::format( "switch.case.{}", caseIndex ) )
			);
		}
		bool canUseSwitch = true;
		std::vector<int64_t> caseDiscriminants( hirSwitch.switchCases.size(), 0 );
		MIRBlockIdentifier defaultTargetBlock = mergeBlock->blockIdentifier;
		for( size_t caseIndex = 0; caseIndex < hirSwitch.switchCases.size(); caseIndex++ ) {
			hir::HIRSwitchCase& switchCase = hirSwitch.switchCases[caseIndex];
			if( switchCase.isDefaultCase ) {
				defaultTargetBlock = caseBlocks[caseIndex]->blockIdentifier;
				continue;
			}
			if( switchCase.casePattern == nullptr ) {
				canUseSwitch = false;
				continue;
			}
			if( switchCase.casePattern->nodeKind == hir::HIRNodeKind::IntegerLiteral ) {
				hir::HIRIntegerLiteral& integerLiteral = static_cast<hir::HIRIntegerLiteral&>( *switchCase.casePattern );
				caseDiscriminants[caseIndex] = static_cast<int64_t>( integerLiteral.integerValue );
			}
			else if( switchCase.casePattern->nodeKind == hir::HIRNodeKind::FieldAccess ) {
				hir::HIRFieldAccess& fieldAccess = static_cast<hir::HIRFieldAccess&>( *switchCase.casePattern );
				bool resolvedEnumDiscriminant = false;
				if( fieldAccess.objectExpression != nullptr && fieldAccess.objectExpression->resolvedType != nullptr ) {
					semantic::EnumTypeSharedPointer enumType = std::dynamic_pointer_cast<semantic::EnumType>(
						fieldAccess.objectExpression->resolvedType
					);
					if( enumType != nullptr ) {
						semantic::EnumVariantInfo* variantInfo = enumType->findVariant( fieldAccess.fieldName );
						if( variantInfo != nullptr ) {
							int64_t variantValue = variantInfo->discriminant;
							if( enumType->astDeclaration != nullptr ) {
								for( size_t variantIndex = 0; variantIndex < enumType->astDeclaration->variants.size(); variantIndex++ ) {
									ast::nodes::EnumVariantSharedPointer& astVariant = enumType->astDeclaration->variants[variantIndex];
									if( astVariant->name == fieldAccess.fieldName && astVariant->backedValue != nullptr ) {
										if( astVariant->backedValue->kind == ast::Node::Kind::IntegerLiteral ) {
											ast::nodes::IntegerLiteralExpression& backedIntegerLiteral = static_cast<ast::nodes::IntegerLiteralExpression&>( *astVariant->backedValue );
											variantValue = backedIntegerLiteral.value;
										}
										break;
									}
								}
							}
							caseDiscriminants[caseIndex] = variantValue;
							resolvedEnumDiscriminant = true;
						}
					}
				}
				if( resolvedEnumDiscriminant == false ) {
					canUseSwitch = false;
				}
			}
			else {
				canUseSwitch = false;
			}
		}
		if( canUseSwitch ) {
			MIRInstruction switchInstruction( MIRInstructionKind::SwitchBranch );
			switchInstruction.sourceOperands.push_back( subjectVariable );
			switchInstruction.defaultSwitchTarget = defaultTargetBlock;
			switchInstruction.sourceLocation = hirSwitch.sourceLocation;
			for( size_t caseIndex = 0; caseIndex < hirSwitch.switchCases.size(); caseIndex++ ) {
				hir::HIRSwitchCase& switchCase = hirSwitch.switchCases[caseIndex];
				if( switchCase.isDefaultCase ) {
					continue;
				}
				switchInstruction.switchBranchTargets.push_back( { caseDiscriminants[caseIndex], caseBlocks[caseIndex]->blockIdentifier } );
			}
			this->emitTerminator( switchInstruction );
		}
		else {
			MIRBlockIdentifier reachedDefaultTarget = defaultTargetBlock;
			bool hasRemainingCases = false;
			for( size_t caseIndex = 0; caseIndex < hirSwitch.switchCases.size(); caseIndex++ ) {
				hir::HIRSwitchCase& switchCase = hirSwitch.switchCases[caseIndex];
				if( switchCase.isDefaultCase ) {
					continue;
				}
				if( switchCase.casePattern == nullptr ) {
					MIRInstruction jumpToCase( MIRInstructionKind::JumpUnconditional );
					jumpToCase.trueBranchTarget = caseBlocks[caseIndex]->blockIdentifier;
					this->emitTerminator( jumpToCase );
					hasRemainingCases = false;
					reachedDefaultTarget = caseBlocks[caseIndex]->blockIdentifier;
					break;
				}
				MIRVariableIdentifier patternVariable = this->lowerExpression( switchCase.casePattern );
				MIRInstruction compareInstruction( MIRInstructionKind::CompareEqual );
				MIRVariableIdentifier compareResultVariable = this->currentFunction->allocateVariable( "_switch_cmp", nullptr, false );
				compareInstruction.destinationVariable = compareResultVariable;
				compareInstruction.sourceOperands.push_back( subjectVariable );
				compareInstruction.sourceOperands.push_back( patternVariable );
				compareInstruction.sourceLocation = hirSwitch.sourceLocation;
				this->emitInstruction( compareInstruction );
				std::shared_ptr<MIRBasicBlock> nextCheckBlock = this->currentFunction->createBasicBlock(
					fmt::format( "switch.next.{}", caseIndex )
				);
				MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
				branchInstruction.sourceOperands.push_back( compareResultVariable );
				branchInstruction.trueBranchTarget = caseBlocks[caseIndex]->blockIdentifier;
				branchInstruction.falseBranchTarget = nextCheckBlock->blockIdentifier;
				branchInstruction.sourceLocation = hirSwitch.sourceLocation;
				this->emitTerminator( branchInstruction );
				this->switchToBlock( nextCheckBlock );
				hasRemainingCases = true;
				reachedDefaultTarget = nextCheckBlock->blockIdentifier;
			}
			if( hasRemainingCases && this->currentBlock->isTerminated == false ) {
				MIRInstruction jumpToDefault( MIRInstructionKind::JumpUnconditional );
				jumpToDefault.trueBranchTarget = defaultTargetBlock;
				this->emitTerminator( jumpToDefault );
			}
			else if( hasRemainingCases == false && this->currentBlock->isTerminated == false ) {
				MIRInstruction jumpToTarget( MIRInstructionKind::JumpUnconditional );
				jumpToTarget.trueBranchTarget = reachedDefaultTarget;
				this->emitTerminator( jumpToTarget );
			}
		}
		for( size_t caseIndex = 0; caseIndex < hirSwitch.switchCases.size(); caseIndex++ ) {
			this->switchToBlock( caseBlocks[caseIndex] );
			hir::HIRSwitchCase& switchCase = hirSwitch.switchCases[caseIndex];
			bool hasBody = ( switchCase.caseBody != nullptr ) && ( switchCase.caseBody->blockStatements.empty() == false );
			if( hasBody ) {
				this->lowerBlock( *switchCase.caseBody );
			}
			if( this->currentBlock->isTerminated == false ) {
				if( hasBody == false ) {
					size_t nextIndex = caseIndex + 1;
					if( nextIndex < caseBlocks.size() ) {
						MIRInstruction jumpToNext( MIRInstructionKind::JumpUnconditional );
						jumpToNext.trueBranchTarget = caseBlocks[nextIndex]->blockIdentifier;
						this->emitTerminator( jumpToNext );
					}
					else {
						MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
						jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
						this->emitTerminator( jumpToMerge );
					}
				}
				else {
					MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
					jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
					this->emitTerminator( jumpToMerge );
				}
			}
		}
		this->switchToBlock( mergeBlock );
	}
	
	std::vector<std::string> MIRLowering::collectExceptionCandidateNames( const semantic::TypeSharedPointer& handlerType ) {
		std::vector<std::string> candidateNames;
		if( handlerType == nullptr ) {
			return candidateNames;
		}
		std::function<std::string( const semantic::TypeSharedPointer& type )> typeNameOf = []( const semantic::TypeSharedPointer& type ) -> std::string {
			if( type == nullptr ) {
				return std::string();
			}
			if( type->qualified.empty() == false ) {
				return type->qualified;
			}
			return type->name;
		};
		std::string targetName = typeNameOf( handlerType );
		if( targetName.empty() ) {
			return candidateNames;
		}
		std::set<std::string> seenNames;
		seenNames.insert( targetName );
		candidateNames.push_back( targetName );
		if( this->typeRegistry == nullptr ) {
			return candidateNames;
		}
		if( handlerType->kind == semantic::Type::Kind::Interface ) {
			for( const std::pair<const std::string, semantic::TypeSharedPointer>& typeEntry : this->typeRegistry->getUserTypes() ) {
				if( typeEntry.second == nullptr || typeEntry.second->kind != semantic::Type::Kind::Class ) {
					continue;
				}
				semantic::ClassType* classPtr = static_cast<semantic::ClassType*>( typeEntry.second.get() );
				std::string entryQualifiedName = typeEntry.second->qualified.empty() == false
					? typeEntry.second->qualified : typeEntry.second->name;
				if( classPtr->implementsInterface( targetName ) || classPtr->implementsInterface( handlerType->name ) ) {
					if( seenNames.find( entryQualifiedName ) == seenNames.end() ) {
						seenNames.insert( entryQualifiedName );
						candidateNames.push_back( entryQualifiedName );
					}
				}
				else {
					semantic::TypeSharedPointer walkClass = typeEntry.second;
					while( walkClass != nullptr && walkClass->kind == semantic::Type::Kind::Class ) {
						semantic::ClassType* walkClassPtr = static_cast<semantic::ClassType*>( walkClass.get() );
						bool implementsTarget = false;
						for( const semantic::TypeSharedPointer& implementedInterface : walkClassPtr->interfaces ) {
							if( implementedInterface == nullptr ) {
								continue;
							}
							std::string interfaceName = implementedInterface->qualified.empty() == false
								? implementedInterface->qualified : implementedInterface->name;
							if( interfaceName == targetName || interfaceName == handlerType->name ||
								implementedInterface->name == handlerType->name ) {
								implementsTarget = true;
								break;
							}
						}
						if( implementsTarget ) {
							if( seenNames.find( entryQualifiedName ) == seenNames.end() ) {
								seenNames.insert( entryQualifiedName );
								candidateNames.push_back( entryQualifiedName );
							}
							break;
						}
						walkClass = walkClassPtr->baseClass;
					}
				}
			}
		}
		else if( handlerType->kind == semantic::Type::Kind::Class ) {
			for( const std::pair<const std::string, semantic::TypeSharedPointer>& typeEntry : this->typeRegistry->getUserTypes() ) {
				if( typeEntry.second == nullptr || typeEntry.second->kind != semantic::Type::Kind::Class ) {
					continue;
				}
				semantic::TypeSharedPointer walkBase = typeEntry.second;
				bool isSubclass = false;
				while( walkBase != nullptr && walkBase->kind == semantic::Type::Kind::Class ) {
					std::string walkName = walkBase->qualified.empty() == false ? walkBase->qualified : walkBase->name;
					if( walkName == targetName ) {
						isSubclass = true;
						break;
					}
					semantic::ClassType* walkBasePtr = static_cast<semantic::ClassType*>( walkBase.get() );
					walkBase = walkBasePtr->baseClass;
				}
				if( isSubclass ) {
					std::string entryName = typeEntry.second->qualified.empty() == false
						? typeEntry.second->qualified : typeEntry.second->name;
					if( seenNames.find( entryName ) == seenNames.end() ) {
						seenNames.insert( entryName );
						candidateNames.push_back( entryName );
					}
				}
			}
		}
		return candidateNames;
	}
	
	bool MIRLowering::hasCleanupInsideLoop( size_t targetLoopDepth ) {
		for( const MIRCleanupEntry& cleanupEntry : this->cleanupStack ) {
			if( cleanupEntry.loopDepth > targetLoopDepth ) {
				return true;
			}
		}
		return false;
	}
	
	MIRCleanupEntry* MIRLowering::pushCleanupEntry( const std::shared_ptr<MIRBasicBlock>& finallyBlock ) {
		MIRCleanupEntry cleanupEntry;
		cleanupEntry.finallyBlock = finallyBlock;
		cleanupEntry.unwindTargetBlockIdentifier = this->activeLandingPad;
		cleanupEntry.loopDepth = this->loopContextStack.size();
		std::string cleanupSuffix = std::to_string( this->cleanupCounter++ );
		semantic::TypeSharedPointer actionType = std::make_shared<semantic::IntegerType>( 64, true );
		cleanupEntry.actionVariable = this->currentFunction->allocateVariable(
			fmt::format( "_pending_action_{}", cleanupSuffix ), actionType, true
		);
		MIRInstruction allocateAction( MIRInstructionKind::AllocateLocal );
		allocateAction.destinationVariable = cleanupEntry.actionVariable;
		allocateAction.operandType = actionType;
		this->emitInstruction( allocateAction );
		semantic::TypeSharedPointer exceptionSlotType = std::make_shared<semantic::Type>(
			semantic::Type::Kind::Pointer, ""
		);
		cleanupEntry.exceptionVariable = this->currentFunction->allocateVariable(
			fmt::format( "_pending_exception_{}", cleanupSuffix ), exceptionSlotType, true
		);
		MIRInstruction allocateException( MIRInstructionKind::AllocateLocal );
		allocateException.destinationVariable = cleanupEntry.exceptionVariable;
		allocateException.operandType = exceptionSlotType;
		this->emitInstruction( allocateException );
		semantic::TypeSharedPointer returnType = this->currentFunction->returnTypeDescriptor;
		if( returnType != nullptr && returnType->kind != semantic::Type::Kind::Void ) {
			cleanupEntry.returnVariable = this->currentFunction->allocateVariable(
				fmt::format( "_pending_return_{}", cleanupSuffix ), returnType, true
			);
			MIRInstruction allocateReturn( MIRInstructionKind::AllocateLocal );
			allocateReturn.destinationVariable = cleanupEntry.returnVariable;
			allocateReturn.operandType = returnType;
			this->emitInstruction( allocateReturn );
		}
		cleanupEntry.loopTargetVariable = this->currentFunction->allocateVariable(
			fmt::format( "_pending_target_{}", cleanupSuffix ), actionType, true
		);
		MIRInstruction allocateLoopTarget( MIRInstructionKind::AllocateLocal );
		allocateLoopTarget.destinationVariable = cleanupEntry.loopTargetVariable;
		allocateLoopTarget.operandType = actionType;
		this->emitInstruction( allocateLoopTarget );
		this->cleanupStack.push_back( cleanupEntry );
		return &this->cleanupStack.back();
	}
	
	void MIRLowering::initializeCleanupEntryState( MIRCleanupEntry& cleanupEntry ) {
		MIRInstruction actionConstant( MIRInstructionKind::ConstantInteger );
		actionConstant.integerConstantValue = 0;
		actionConstant.destinationVariable = this->currentFunction->allocateVariable( "_pending_action_initial", nullptr, false );
		this->emitInstruction( actionConstant );
		MIRInstruction actionStore( MIRInstructionKind::StoreVariable );
		actionStore.destinationVariable = cleanupEntry.actionVariable;
		actionStore.sourceOperands.push_back( actionConstant.destinationVariable );
		this->emitInstruction( actionStore );
		MIRInstruction exceptionConstant( MIRInstructionKind::ConstantNone );
		exceptionConstant.destinationVariable = this->currentFunction->allocateVariable( "_pending_exception_initial", nullptr, false );
		this->emitInstruction( exceptionConstant );
		MIRInstruction exceptionStore( MIRInstructionKind::StoreVariable );
		exceptionStore.destinationVariable = cleanupEntry.exceptionVariable;
		exceptionStore.sourceOperands.push_back( exceptionConstant.destinationVariable );
		this->emitInstruction( exceptionStore );
	}
	
	void MIRLowering::setCleanupActionValue( MIRCleanupEntry& cleanupEntry, int64_t actionValue ) {
		MIRInstruction actionConstant( MIRInstructionKind::ConstantInteger );
		actionConstant.integerConstantValue = actionValue;
		actionConstant.destinationVariable = this->currentFunction->allocateVariable( "_pending_action_value", nullptr, false );
		this->emitInstruction( actionConstant );
		MIRInstruction actionStore( MIRInstructionKind::StoreVariable );
		actionStore.destinationVariable = cleanupEntry.actionVariable;
		actionStore.sourceOperands.push_back( actionConstant.destinationVariable );
		this->emitInstruction( actionStore );
	}
	
	void MIRLowering::setCleanupEntryReturn( MIRCleanupEntry& cleanupEntry, MIRVariableIdentifier returnValueVar ) {
		if( cleanupEntry.returnVariable == INVALID_VARIABLE_IDENTIFIER || returnValueVar == INVALID_VARIABLE_IDENTIFIER ) {
			return;
		}
		MIRInstruction returnStore( MIRInstructionKind::StoreVariable );
		returnStore.destinationVariable = cleanupEntry.returnVariable;
		returnStore.sourceOperands.push_back( returnValueVar );
		this->emitInstruction( returnStore );
	}
	
	void MIRLowering::setCleanupEntryException( MIRCleanupEntry& cleanupEntry, MIRVariableIdentifier exceptionVar ) {
		if( exceptionVar == INVALID_VARIABLE_IDENTIFIER ) {
			return;
		}
		MIRInstruction exceptionStore( MIRInstructionKind::StoreVariable );
		exceptionStore.destinationVariable = cleanupEntry.exceptionVariable;
		exceptionStore.sourceOperands.push_back( exceptionVar );
		this->emitInstruction( exceptionStore );
	}
	
	void MIRLowering::unwindCleanupForAbruptExit( int64_t actionValue, MIRVariableIdentifier pendingReturnValue, MIRBlockIdentifier pendingLoopTarget, size_t targetLoopDepth ) {
		MIRCleanupEntry* targetEntry = nullptr;
		if( actionValue == 2 ) {
			if( this->cleanupStack.empty() == false ) {
				targetEntry = &this->cleanupStack.back();
			}
		}
		else {
			for( std::deque<MIRCleanupEntry>::reverse_iterator entryIterator = this->cleanupStack.rbegin(); entryIterator != this->cleanupStack.rend(); ++entryIterator ) {
				if( entryIterator->loopDepth > targetLoopDepth ) {
					targetEntry = &*entryIterator;
					break;
				}
			}
		}
		if( targetEntry == nullptr ) {
			return;
		}
		this->setCleanupActionValue( *targetEntry, actionValue );
		if( actionValue == 2 ) {
			this->setCleanupEntryReturn( *targetEntry, pendingReturnValue );
		}
		else {
			MIRInstruction targetConstant( MIRInstructionKind::ConstantInteger );
			targetConstant.integerConstantValue = static_cast<int64_t>( pendingLoopTarget );
			targetConstant.destinationVariable = this->currentFunction->allocateVariable( "_pending_target_value", nullptr, false );
			this->emitInstruction( targetConstant );
			MIRInstruction targetStore( MIRInstructionKind::StoreVariable );
			targetStore.destinationVariable = targetEntry->loopTargetVariable;
			targetStore.sourceOperands.push_back( targetConstant.destinationVariable );
			this->emitInstruction( targetStore );
			bool targetRecorded = false;
			for( const std::pair<MIRBlockIdentifier, size_t>& recordedTarget : targetEntry->pendingLoopTargets ) {
				if( recordedTarget.first == pendingLoopTarget ) {
					targetRecorded = true;
					break;
				}
			}
			if( targetRecorded == false ) {
				targetEntry->pendingLoopTargets.push_back( std::make_pair( pendingLoopTarget, targetLoopDepth ) );
			}
		}
		MIRInstruction jumpInstruction( MIRInstructionKind::JumpUnconditional );
		jumpInstruction.trueBranchTarget = targetEntry->finallyBlock->blockIdentifier;
		this->emitTerminator( jumpInstruction );
	}
	
	void MIRLowering::propagateCleanupExitThroughCleanups( int64_t actionValue, MIRVariableIdentifier pendingReturnValue, MIRBlockIdentifier pendingLoopTarget ) {
		if( this->cleanupStack.empty() ) {
			return;
		}
		for( MIRCleanupEntry& cleanupEntry : this->cleanupStack ) {
			this->setCleanupActionValue( cleanupEntry, actionValue );
			if( actionValue == 2 ) {
				this->setCleanupEntryReturn( cleanupEntry, pendingReturnValue );
			}
		}
		( void )pendingLoopTarget;
		MIRInstruction jumpInstruction( MIRInstructionKind::JumpUnconditional );
		jumpInstruction.trueBranchTarget = this->cleanupStack.back().finallyBlock->blockIdentifier;
		this->emitTerminator( jumpInstruction );
	}
	
	void MIRLowering::emitFinallyExitDispatch( const MIRCleanupEntry& cleanupEntry, std::shared_ptr<MIRBasicBlock> mergeBlock ) {
		if( this->currentBlock == nullptr || this->currentBlock->isTerminated ) {
			return;
		}
		std::shared_ptr<MIRBasicBlock> throwBlock = this->currentFunction->createBasicBlock( "finally.throw" );
		std::shared_ptr<MIRBasicBlock> returnBlock = this->currentFunction->createBasicBlock( "finally.return" );
		std::shared_ptr<MIRBasicBlock> loopExitBlock = this->currentFunction->createBasicBlock( "finally.loopexit" );
		MIRInstruction actionLoad( MIRInstructionKind::LoadVariable );
		actionLoad.sourceOperands.push_back( cleanupEntry.actionVariable );
		actionLoad.destinationVariable = this->currentFunction->allocateVariable( "_pending_action_loaded", nullptr, false );
		this->emitInstruction( actionLoad );
		MIRInstruction dispatchInstruction( MIRInstructionKind::SwitchBranch );
		dispatchInstruction.sourceOperands.push_back( actionLoad.destinationVariable );
		dispatchInstruction.switchBranchTargets.push_back(
			std::make_pair( static_cast<int64_t>( 0 ), mergeBlock->blockIdentifier )
		);
		dispatchInstruction.switchBranchTargets.push_back(
			std::make_pair( static_cast<int64_t>( 1 ), throwBlock->blockIdentifier )
		);
		dispatchInstruction.switchBranchTargets.push_back(
			std::make_pair( static_cast<int64_t>( 2 ), returnBlock->blockIdentifier )
		);
		dispatchInstruction.switchBranchTargets.push_back(
			std::make_pair( static_cast<int64_t>( 3 ), loopExitBlock->blockIdentifier )
		);
		dispatchInstruction.defaultSwitchTarget = mergeBlock->blockIdentifier;
		this->emitTerminator( dispatchInstruction );
		this->switchToBlock( throwBlock );
		MIRInstruction exceptionLoad( MIRInstructionKind::LoadVariable );
		exceptionLoad.sourceOperands.push_back( cleanupEntry.exceptionVariable );
		exceptionLoad.destinationVariable = this->currentFunction->allocateVariable( "_pending_exception_loaded", nullptr, false );
		this->emitInstruction( exceptionLoad );
		MIRInstruction resumeInstruction( MIRInstructionKind::ResumeException );
		resumeInstruction.sourceOperands.push_back( exceptionLoad.destinationVariable );
		resumeInstruction.landingPadTarget = cleanupEntry.unwindTargetBlockIdentifier;
		this->emitTerminator( resumeInstruction );
		this->switchToBlock( returnBlock );
		MIRVariableIdentifier loadedReturnValue = INVALID_VARIABLE_IDENTIFIER;
		if( cleanupEntry.returnVariable != INVALID_VARIABLE_IDENTIFIER ) {
			MIRInstruction returnLoad( MIRInstructionKind::LoadVariable );
			returnLoad.sourceOperands.push_back( cleanupEntry.returnVariable );
			returnLoad.destinationVariable = this->currentFunction->allocateVariable( "_pending_return_loaded", nullptr, false );
			this->emitInstruction( returnLoad );
			loadedReturnValue = returnLoad.destinationVariable;
		}
		if( this->cleanupStack.empty() == false ) {
			this->propagateCleanupExitThroughCleanups( 2, loadedReturnValue, INVALID_BLOCK_IDENTIFIER );
		}
		else {
			MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
			if( loadedReturnValue != INVALID_VARIABLE_IDENTIFIER ) {
				returnInstruction.sourceOperands.push_back( loadedReturnValue );
			}
			this->emitTerminator( returnInstruction );
		}
		this->switchToBlock( loopExitBlock );
		this->emitLoopCleanupDispatch( cleanupEntry );
	}
	
	void MIRLowering::emitLoopCleanupDispatch( const MIRCleanupEntry& cleanupEntry ) {
		if( cleanupEntry.pendingLoopTargets.empty() ) {
			MIRInstruction unreachableInstruction( MIRInstructionKind::Unreachable );
			this->emitTerminator( unreachableInstruction );
			return;
		}
		MIRInstruction targetLoad( MIRInstructionKind::LoadVariable );
		targetLoad.sourceOperands.push_back( cleanupEntry.loopTargetVariable );
		targetLoad.destinationVariable = this->currentFunction->allocateVariable( "_pending_target_loaded", nullptr, false );
		this->emitInstruction( targetLoad );
		std::vector<std::pair<MIRBlockIdentifier, size_t>> recordedTargets = cleanupEntry.pendingLoopTargets;
		std::vector<std::shared_ptr<MIRBasicBlock>> targetBlocks;
		MIRInstruction targetSwitch( MIRInstructionKind::SwitchBranch );
		targetSwitch.sourceOperands.push_back( targetLoad.destinationVariable );
		for( const std::pair<MIRBlockIdentifier, size_t>& recordedTarget : recordedTargets ) {
			std::shared_ptr<MIRBasicBlock> targetBlock = this->currentFunction->createBasicBlock( "finally.looptarget" );
			targetBlocks.push_back( targetBlock );
			targetSwitch.switchBranchTargets.push_back(
				std::make_pair( static_cast<int64_t>( recordedTarget.first ), targetBlock->blockIdentifier )
			);
		}
		std::shared_ptr<MIRBasicBlock> invalidTargetBlock = this->currentFunction->createBasicBlock( "finally.looptarget.invalid" );
		targetSwitch.defaultSwitchTarget = invalidTargetBlock->blockIdentifier;
		this->emitTerminator( targetSwitch );
		for( size_t targetIndex = 0; targetIndex < recordedTargets.size(); targetIndex++ ) {
			this->switchToBlock( targetBlocks[targetIndex] );
			MIRBlockIdentifier loopTarget = recordedTargets[targetIndex].first;
			size_t targetLoopDepth = recordedTargets[targetIndex].second;
			MIRCleanupEntry* outerEntry = nullptr;
			for( std::deque<MIRCleanupEntry>::reverse_iterator entryIterator = this->cleanupStack.rbegin(); entryIterator != this->cleanupStack.rend(); ++entryIterator ) {
				if( entryIterator->loopDepth > targetLoopDepth ) {
					outerEntry = &*entryIterator;
					break;
				}
			}
			if( outerEntry != nullptr ) {
				MIRInstruction outerTargetStore( MIRInstructionKind::StoreVariable );
				outerTargetStore.destinationVariable = outerEntry->loopTargetVariable;
				outerTargetStore.sourceOperands.push_back( targetLoad.destinationVariable );
				this->emitInstruction( outerTargetStore );
				bool targetRecorded = false;
				for( const std::pair<MIRBlockIdentifier, size_t>& recordedTarget : outerEntry->pendingLoopTargets ) {
					if( recordedTarget.first == loopTarget ) {
						targetRecorded = true;
						break;
					}
				}
				if( targetRecorded == false ) {
					outerEntry->pendingLoopTargets.push_back( std::make_pair( loopTarget, targetLoopDepth ) );
				}
				this->setCleanupActionValue( *outerEntry, 3 );
				MIRInstruction jumpInstruction( MIRInstructionKind::JumpUnconditional );
				jumpInstruction.trueBranchTarget = outerEntry->finallyBlock->blockIdentifier;
				this->emitTerminator( jumpInstruction );
			}
			else {
				MIRInstruction jumpInstruction( MIRInstructionKind::JumpUnconditional );
				jumpInstruction.trueBranchTarget = loopTarget;
				this->emitTerminator( jumpInstruction );
			}
		}
		this->switchToBlock( invalidTargetBlock );
		MIRInstruction unreachableInstruction( MIRInstructionKind::Unreachable );
		this->emitTerminator( unreachableInstruction );
	}
	
	void MIRLowering::lowerTryCatch( hir::HIRTryCatch& hirTryCatch ) {
		MIRBlockIdentifier previousLandingPad = this->activeLandingPad;
		std::shared_ptr<MIRBasicBlock> tryBlock = this->currentFunction->createBasicBlock( "try.body" );
		std::shared_ptr<MIRBasicBlock> mergeBlock = this->currentFunction->createBasicBlock( "try.merge" );
		std::shared_ptr<MIRBasicBlock> landingPadBlock = this->currentFunction->createBasicBlock( "try.landing" );
		std::shared_ptr<MIRBasicBlock> finallyBlock = nullptr;
		std::shared_ptr<MIRBasicBlock> throwPrepBlock = nullptr;
		std::shared_ptr<MIRBasicBlock> catchLandingPadBlock = nullptr;
		MIRCleanupEntry* cleanupEntry = nullptr;
		if( hirTryCatch.finallyBody != nullptr ) {
			finallyBlock = this->currentFunction->createBasicBlock( "finally" );
			throwPrepBlock = this->currentFunction->createBasicBlock( "try.throwprep" );
			cleanupEntry = this->pushCleanupEntry( finallyBlock );
			this->initializeCleanupEntryState( *cleanupEntry );
		}
		if( finallyBlock != nullptr && hirTryCatch.exceptionHandlers.empty() == false ) {
			catchLandingPadBlock = this->currentFunction->createBasicBlock( "catch.landing" );
		}
		MIRInstruction jumpToTry( MIRInstructionKind::JumpUnconditional );
		jumpToTry.trueBranchTarget = tryBlock->blockIdentifier;
		this->emitTerminator( jumpToTry );
		MIRBlockIdentifier postTryCatchTarget = mergeBlock->blockIdentifier;
		if( finallyBlock != nullptr ) {
			postTryCatchTarget = finallyBlock->blockIdentifier;
		}
		this->switchToBlock( tryBlock );
		this->activeLandingPad = landingPadBlock->blockIdentifier;
		if( hirTryCatch.tryBody != nullptr ) {
			this->lowerBlock( *hirTryCatch.tryBody );
		}
		this->activeLandingPad = previousLandingPad;
		if( this->currentBlock->isTerminated == false ) {
			if( cleanupEntry != nullptr ) {
				this->setCleanupActionValue( *cleanupEntry, 0 );
			}
			MIRInstruction jumpAfterTry( MIRInstructionKind::JumpUnconditional );
			jumpAfterTry.trueBranchTarget = postTryCatchTarget;
			this->emitTerminator( jumpAfterTry );
		}
		this->switchToBlock( landingPadBlock );
		MIRInstruction landingPadInstruction( MIRInstructionKind::LandingPad );
		landingPadInstruction.sourceLocation = hirTryCatch.sourceLocation;
		MIRVariableIdentifier exceptionVariable = this->currentFunction->allocateVariable( "_caught_exception", nullptr, false );
		landingPadInstruction.destinationVariable = exceptionVariable;
		landingPadInstruction.landingPadTarget = previousLandingPad;
		MIRVariableIdentifier unwindExceptionVariable = INVALID_VARIABLE_IDENTIFIER;
		if( finallyBlock != nullptr ) {
			unwindExceptionVariable = this->currentFunction->allocateVariable( "_caught_unwind", nullptr, false );
			landingPadInstruction.unwindExceptionVariable = unwindExceptionVariable;
		}
		std::vector<std::shared_ptr<MIRBasicBlock>> handlerBlocks;
		for( size_t handlerIndex = 0; handlerIndex < hirTryCatch.exceptionHandlers.size(); handlerIndex++ ) {
			hir::HIRExceptionHandler& handler = hirTryCatch.exceptionHandlers[handlerIndex];
			std::shared_ptr<MIRBasicBlock> handlerBlock = this->currentFunction->createBasicBlock(
				fmt::format( "catch.handler.{}", handlerIndex )
			);
			handlerBlocks.push_back( handlerBlock );
			landingPadInstruction.exceptionHandlerTargets.push_back( handlerBlock->blockIdentifier );
			std::vector<std::string> handlerTypeNames;
			for( const semantic::TypeSharedPointer& exceptionType : handler.exceptionTypes ) {
				std::vector<std::string> candidateNames = this->collectExceptionCandidateNames( exceptionType );
				for( const std::string& candidateName : candidateNames ) {
					handlerTypeNames.push_back( candidateName );
				}
			}
			landingPadInstruction.exceptionHandlerTypeNames.push_back( handlerTypeNames );
		}
		if( throwPrepBlock != nullptr ) {
			landingPadInstruction.noMatchCleanupTarget = throwPrepBlock->blockIdentifier;
		}
		this->emitInstruction( landingPadInstruction );
		MIRInstruction landingPadTerminator( MIRInstructionKind::JumpUnconditional );
		if( throwPrepBlock != nullptr ) {
			landingPadTerminator.trueBranchTarget = throwPrepBlock->blockIdentifier;
		}
		else if( handlerBlocks.empty() == false ) {
			landingPadTerminator.trueBranchTarget = handlerBlocks.front()->blockIdentifier;
		}
		else {
			landingPadTerminator.trueBranchTarget = postTryCatchTarget;
		}
		this->emitTerminator( landingPadTerminator );
		if( throwPrepBlock != nullptr ) {
			this->switchToBlock( throwPrepBlock );
			this->setCleanupActionValue( *cleanupEntry, 1 );
			this->setCleanupEntryException( *cleanupEntry, unwindExceptionVariable );
			MIRInstruction jumpToFinally( MIRInstructionKind::JumpUnconditional );
			jumpToFinally.trueBranchTarget = finallyBlock->blockIdentifier;
			this->emitTerminator( jumpToFinally );
		}
		if( catchLandingPadBlock != nullptr ) {
			this->switchToBlock( catchLandingPadBlock );
			MIRInstruction catchLandingPadInstruction( MIRInstructionKind::LandingPad );
			catchLandingPadInstruction.sourceLocation = hirTryCatch.sourceLocation;
			MIRVariableIdentifier catchExceptionVariable = this->currentFunction->allocateVariable( "_caught_exception_catch", nullptr, false );
			catchLandingPadInstruction.destinationVariable = catchExceptionVariable;
			catchLandingPadInstruction.landingPadTarget = previousLandingPad;
			MIRVariableIdentifier catchUnwindVariable = this->currentFunction->allocateVariable( "_caught_unwind_catch", nullptr, false );
			catchLandingPadInstruction.unwindExceptionVariable = catchUnwindVariable;
			this->emitInstruction( catchLandingPadInstruction );
			this->setCleanupActionValue( *cleanupEntry, 1 );
			this->setCleanupEntryException( *cleanupEntry, catchUnwindVariable );
			MIRInstruction jumpToFinally( MIRInstructionKind::JumpUnconditional );
			jumpToFinally.trueBranchTarget = finallyBlock->blockIdentifier;
			this->emitTerminator( jumpToFinally );
		}
		for( size_t handlerIndex = 0; handlerIndex < hirTryCatch.exceptionHandlers.size(); handlerIndex++ ) {
			hir::HIRExceptionHandler& handler = hirTryCatch.exceptionHandlers[handlerIndex];
			this->switchToBlock( handlerBlocks[handlerIndex] );
			MIRBlockIdentifier handlerLandingPad = this->activeLandingPad;
			if( catchLandingPadBlock != nullptr ) {
				this->activeLandingPad = catchLandingPadBlock->blockIdentifier;
			}
			if( handler.exceptionVariableName.empty() == false ) {
				semantic::TypeSharedPointer handlerType = handler.exceptionTypes.empty() ? nullptr : handler.exceptionTypes[0];
				MIRVariableIdentifier handlerVariable = this->currentFunction->allocateVariable(
					handler.exceptionVariableName, handlerType, false
				);
				this->variableNameMap[handler.exceptionVariableName] = handlerVariable;
				MIRInstruction copyException( MIRInstructionKind::CopyValue );
				copyException.destinationVariable = handlerVariable;
				copyException.sourceOperands.push_back( exceptionVariable );
				this->emitInstruction( copyException );
			}
			if( handler.handlerBody != nullptr ) {
				this->lowerBlock( *handler.handlerBody );
			}
			this->activeLandingPad = handlerLandingPad;
			if( this->currentBlock->isTerminated == false ) {
				if( cleanupEntry != nullptr ) {
					this->setCleanupActionValue( *cleanupEntry, 0 );
				}
				MIRInstruction jumpAfterCatch( MIRInstructionKind::JumpUnconditional );
				jumpAfterCatch.trueBranchTarget = postTryCatchTarget;
				this->emitTerminator( jumpAfterCatch );
			}
		}
		if( finallyBlock != nullptr ) {
			MIRCleanupEntry finalEntry = this->cleanupStack.back();
			this->cleanupStack.pop_back();
			this->activeLandingPad = previousLandingPad;
			this->switchToBlock( finallyBlock );
			this->lowerBlock( *hirTryCatch.finallyBody );
			this->emitFinallyExitDispatch( finalEntry, mergeBlock );
		}
		this->switchToBlock( mergeBlock );
	}
	void MIRLowering::lowerDefer( hir::HIRDefer& hirDefer ) {
		if( hirDefer.deferredStatement != nullptr ) {
			this->deferredStatements.push_back( hirDefer.deferredStatement );
		}
	}
	
	void MIRLowering::emitDeferredStatements() {
		for( std::vector<hir::HIRNodeSharedPointer>::reverse_iterator deferIterator = this->deferredStatements.rbegin();
			 deferIterator != this->deferredStatements.rend(); ++deferIterator ) {
			this->lowerStatement( *deferIterator );
		}
	}
	
	void MIRLowering::collectFunctionNames( const std::shared_ptr<hir::HIRFunctionDefinition>& functionDefinition ) {
		if( functionDefinition == nullptr ) {
			return;
		}
		this->resolvableNames.insert( functionDefinition->functionName );
		if( functionDefinition->mangledName.empty() == false ) {
			this->resolvableNames.insert( functionDefinition->mangledName );
		}
		if( functionDefinition->ownerClassName.empty() == false ) {
			this->resolvableNames.insert( fmt::format( "{}.{}", functionDefinition->ownerClassName, functionDefinition->functionName ) );
		}
		for( const std::shared_ptr<hir::HIRFunctionDefinition>& nestedFunction : functionDefinition->nestedFunctionDefinitions ) {
			this->collectFunctionNames( nestedFunction );
		}
	}
	
	void MIRLowering::collectResolvableNames( hir::HIRModule& hirModule ) {
		this->resolvableNames.clear();
		for( const std::shared_ptr<hir::HIRFunctionDefinition>& functionDefinition : hirModule.functionDefinitions ) {
			this->collectFunctionNames( functionDefinition );
		}
		for( const std::shared_ptr<hir::HIRClassDefinition>& classDefinition : hirModule.classDefinitions ) {
			if( classDefinition == nullptr ) {
				continue;
			}
			this->resolvableNames.insert( classDefinition->className );
			if( classDefinition->classQualifiedName.empty() == false ) {
				this->resolvableNames.insert( classDefinition->classQualifiedName );
			}
			for( const std::shared_ptr<hir::HIRFunctionDefinition>& method : classDefinition->methodDefinitions ) {
				this->collectFunctionNames( method );
			}
		}
		for( const std::shared_ptr<hir::HIRStructDefinition>& structDefinition : hirModule.structDefinitions ) {
			if( structDefinition == nullptr ) {
				continue;
			}
			this->resolvableNames.insert( structDefinition->structName );
			if( structDefinition->structQualifiedName.empty() == false ) {
				this->resolvableNames.insert( structDefinition->structQualifiedName );
			}
			for( const std::shared_ptr<hir::HIRFunctionDefinition>& method : structDefinition->methodDefinitions ) {
				this->collectFunctionNames( method );
			}
		}
		for( const std::shared_ptr<hir::HIREnumDefinition>& enumDefinition : hirModule.enumDefinitions ) {
			if( enumDefinition == nullptr ) {
				continue;
			}
			this->resolvableNames.insert( enumDefinition->enumName );
			if( enumDefinition->enumQualifiedName.empty() == false ) {
				this->resolvableNames.insert( enumDefinition->enumQualifiedName );
			}
			for( const std::shared_ptr<hir::HIRFunctionDefinition>& method : enumDefinition->methodDefinitions ) {
				this->collectFunctionNames( method );
			}
		}
		for( const std::shared_ptr<hir::HIRInterfaceDefinition>& interfaceDefinition : hirModule.interfaceDefinitions ) {
			if( interfaceDefinition == nullptr ) {
				continue;
			}
			this->resolvableNames.insert( interfaceDefinition->interfaceName );
			if( interfaceDefinition->interfaceQualifiedName.empty() == false ) {
				this->resolvableNames.insert( interfaceDefinition->interfaceQualifiedName );
			}
			for( const std::shared_ptr<hir::HIRFunctionDefinition>& method : interfaceDefinition->methodDefinitions ) {
				this->collectFunctionNames( method );
			}
		}
		for( const std::shared_ptr<hir::HIRGlobalVariableDefinition>& globalDefinition : hirModule.globalVariableDefinitions ) {
			if( globalDefinition != nullptr ) {
				this->resolvableNames.insert( globalDefinition->variableName );
			}
		}
		for( const std::shared_ptr<hir::HIRConstantDefinition>& constantDefinition : hirModule.constantDefinitions ) {
			if( constantDefinition != nullptr ) {
				this->resolvableNames.insert( constantDefinition->constantName );
			}
		}
		for( const std::shared_ptr<hir::HIRExternFunctionDeclaration>& externDeclaration : hirModule.externFunctionDeclarations ) {
			if( externDeclaration == nullptr ) {
				continue;
			}
			this->resolvableNames.insert( externDeclaration->functionName );
			if( externDeclaration->linkageName.empty() == false ) {
				this->resolvableNames.insert( externDeclaration->linkageName );
			}
		}
	}
	
	bool MIRLowering::isResolvableIdentifierName( const std::string& identifierName ) {
		if( identifierName.empty() ) {
			return false;
		}
		if( this->resolvableNames.count( identifierName ) > 0 ) {
			return true;
		}
		if( this->typeRegistry != nullptr && this->typeRegistry->lookupType( identifierName ) != nullptr ) {
			return true;
		}
		if( this->currentModule != nullptr ) {
			for( const std::shared_ptr<MIRFunctionDefinition>& functionDefinition : this->currentModule->functionDefinitions ) {
				if( functionDefinition == nullptr ) {
					continue;
				}
				if( functionDefinition->functionName == identifierName || functionDefinition->mangledFunctionName == identifierName ) {
					return true;
				}
				if( functionDefinition->ownerClassQualifiedName.empty() == false &&
					fmt::format( "{}.{}", functionDefinition->ownerClassQualifiedName, functionDefinition->functionName ) == identifierName ) {
					return true;
				}
			}
			if( this->currentModule->globalVariables.count( identifierName ) > 0 ) {
				return true;
			}
			if( this->currentModule->moduleConstants.count( identifierName ) > 0 ) {
				return true;
			}
			for( const MIRExternFunction& externFunction : this->currentModule->externFunctions ) {
				if( externFunction.functionName == identifierName || externFunction.linkageName == identifierName ) {
					return true;
				}
			}
		}
		return false;
	}
	
	MIRVariableIdentifier MIRLowering::lowerImplicitFieldAddress( const std::string& fieldName, const semantic::TypeSharedPointer& fieldType, const lookup::SourceSharedPointer& sourceLocation ) {
		if( this->currentClassName.empty() || this->typeRegistry == nullptr ) {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		std::unordered_map<std::string, MIRVariableIdentifier>::iterator selfLookup = this->variableNameMap.find( semantic::qualname::identifier::Self );
		if( selfLookup == this->variableNameMap.end() ) {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		semantic::TypeSharedPointer ownerType = this->typeRegistry->lookupType( this->currentClassName );
		if( ownerType == nullptr ) {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		semantic::FieldInfo* fieldInfo = nullptr;
		if( ownerType->kind == semantic::Type::Kind::Struct ) {
			semantic::StructType* structWalker = static_cast<semantic::StructType*>( ownerType.get() );
			fieldInfo = structWalker->findField( fieldName );
		}
		else if( ownerType->kind == semantic::Type::Kind::Class ) {
			semantic::ClassType* classWalker = static_cast<semantic::ClassType*>( ownerType.get() );
			while( classWalker != nullptr && fieldInfo == nullptr ) {
				fieldInfo = classWalker->findField( fieldName );
				if( fieldInfo == nullptr && classWalker->baseClass != nullptr && classWalker->baseClass->kind == semantic::Type::Kind::Class ) {
					classWalker = static_cast<semantic::ClassType*>( classWalker->baseClass.get() );
				}
				else {
					classWalker = nullptr;
				}
			}
		}
		else {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		if( fieldInfo == nullptr || fieldInfo->isStatic ) {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		int fieldIndex = -1;
		std::string layoutName = this->currentClassName;
		size_t bracketPosition = layoutName.find( '<' );
		if( bracketPosition != std::string::npos ) {
			layoutName = layoutName.substr( 0, bracketPosition );
		}
		if( this->currentModule->typeLayoutTable.count( layoutName ) > 0 ) {
			const TypeLayoutDescriptor& layout = this->currentModule->typeLayoutTable[layoutName];
			for( size_t fieldPosition = 0; fieldPosition < layout.fieldNames.size(); fieldPosition++ ) {
				if( layout.fieldNames[fieldPosition] == fieldName ) {
					fieldIndex = static_cast<int>( fieldPosition );
					break;
				}
			}
		}
		if( fieldIndex < 0 ) {
			fieldIndex = fieldInfo->index;
		}
		if( fieldIndex < 0 ) {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		semantic::TypeSharedPointer resolvedFieldType = fieldType != nullptr ? fieldType : fieldInfo->type;
		MIRInstruction addressInstruction( MIRInstructionKind::ComputeFieldAddress );
		addressInstruction.sourceOperands.push_back( selfLookup->second );
		addressInstruction.fieldAccessName = fieldName;
		addressInstruction.fieldLayoutIndex = fieldIndex;
		addressInstruction.operandType = resolvedFieldType;
		addressInstruction.sourceLocation = sourceLocation;
		addressInstruction.destinationVariable = this->currentFunction->allocateVariable(
			fmt::format( "_implicit_field_{}", fieldName ), resolvedFieldType, false
		);
		return this->emitInstruction( addressInstruction );
	}
	
	MIRVariableIdentifier MIRLowering::lowerFunctionSymbolToCallable( const std::string& targetName, const semantic::TypeSharedPointer& callableType, const lookup::SourceSharedPointer& sourceLocation ) {
		std::vector<semantic::TypeSharedPointer> adaptorParameterTypes;
		semantic::TypeSharedPointer adaptorReturnType = nullptr;
		if( callableType != nullptr && callableType->kind == semantic::Type::Kind::Callable ) {
			semantic::CallableTypeSharedPointer callableTypePointer = std::static_pointer_cast<semantic::CallableType>( callableType );
			adaptorParameterTypes = callableTypePointer->parameterTypes;
			adaptorReturnType = callableTypePointer->returnType;
		}
		else if( callableType != nullptr && callableType->kind == semantic::Type::Kind::Function ) {
			semantic::FunctionTypeSharedPointer functionTypePointer = std::static_pointer_cast<semantic::FunctionType>( callableType );
			adaptorParameterTypes = functionTypePointer->parameterTypes;
			adaptorReturnType = functionTypePointer->returnType;
		}
		std::string adaptorName = fmt::format( "_UR_fn_adapt_{}", this->lambdaCounter++ );
		std::shared_ptr<MIRFunctionDefinition> savedFunction = this->currentFunction;
		std::shared_ptr<MIRBasicBlock> savedBlock = this->currentBlock;
		std::unordered_map<std::string, MIRVariableIdentifier> savedVariableNameMap = this->variableNameMap;
		std::string savedClassName = this->currentClassName;
		std::string savedParentClassName = this->currentParentClassName;
		MIRInstructionIdentifier savedNextInstruction = this->nextInstructionIdentifier;
		std::shared_ptr<MIRFunctionDefinition> adaptorFunction = std::make_shared<MIRFunctionDefinition>();
		adaptorFunction->functionName = adaptorName;
		adaptorFunction->returnTypeDescriptor = adaptorReturnType;
		adaptorFunction->sourceLocation = sourceLocation;
		this->currentFunction = adaptorFunction;
		this->nextInstructionIdentifier = 0;
		this->variableNameMap.clear();
		this->currentClassName = "";
		this->currentParentClassName = "";
		std::shared_ptr<MIRBasicBlock> adaptorEntry = adaptorFunction->createBasicBlock( "entry" );
		this->switchToBlock( adaptorEntry );
		adaptorFunction->entryBlockIdentifier = adaptorEntry->blockIdentifier;
		std::vector<MIRVariableIdentifier> explicitParamVars;
		for( size_t parameterIndex = 0; parameterIndex < adaptorParameterTypes.size(); parameterIndex++ ) {
			std::string parameterName = fmt::format( "__arg{}", parameterIndex );
			MIRVariableIdentifier parameterVariable = adaptorFunction->allocateVariable(
				parameterName, adaptorParameterTypes[parameterIndex], false
			);
			adaptorFunction->variableDescriptorTable[parameterVariable].isParameterVariable = true;
			adaptorFunction->parameterVariableIdentifiers.push_back( parameterVariable );
			explicitParamVars.push_back( parameterVariable );
		}
		semantic::TypeSharedPointer environmentPointerType = std::make_shared<semantic::Type>( semantic::Type::Kind::Pointer, "ptr" );
		MIRVariableIdentifier environmentParam = adaptorFunction->allocateVariable( "__env", environmentPointerType, false );
		adaptorFunction->variableDescriptorTable[environmentParam].isParameterVariable = true;
		adaptorFunction->parameterVariableIdentifiers.push_back( environmentParam );
		MIRInstruction callInstruction( MIRInstructionKind::CallFunction );
		callInstruction.calledFunctionQualifiedName = targetName;
		for( MIRVariableIdentifier paramVar : explicitParamVars ) {
			callInstruction.sourceOperands.push_back( paramVar );
		}
		callInstruction.operandType = adaptorReturnType;
		if( adaptorReturnType != nullptr && adaptorReturnType->kind != semantic::Type::Kind::Void ) {
			MIRVariableIdentifier resultVariable = adaptorFunction->allocateVariable( "_adapt.result", adaptorReturnType, false );
			callInstruction.destinationVariable = resultVariable;
			this->emitInstruction( callInstruction );
			MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
			returnInstruction.sourceOperands.push_back( resultVariable );
			this->emitTerminator( returnInstruction );
		}
		else {
			this->emitInstruction( callInstruction );
			MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
			this->emitTerminator( returnInstruction );
		}
		this->currentModule->functionDefinitions.push_back( adaptorFunction );
		this->currentFunction = savedFunction;
		this->currentBlock = savedBlock;
		this->variableNameMap = savedVariableNameMap;
		this->currentClassName = savedClassName;
		this->currentParentClassName = savedParentClassName;
		this->nextInstructionIdentifier = savedNextInstruction;
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
			"_fn_callable", callableType, false
		);
		MIRInstruction makeClosureInstruction( MIRInstructionKind::MakeClosure );
		makeClosureInstruction.destinationVariable = resultVariable;
		makeClosureInstruction.calledFunctionQualifiedName = adaptorName;
		makeClosureInstruction.operandType = callableType;
		makeClosureInstruction.sourceLocation = sourceLocation;
		return this->emitInstruction( makeClosureInstruction );
	}

	MIRVariableIdentifier MIRLowering::lowerExpression( const hir::HIRNodeSharedPointer& hirExpression ) {
		if( hirExpression == nullptr ) {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		switch( hirExpression->nodeKind ) {
			case hir::HIRNodeKind::IntegerLiteral: {
				hir::HIRIntegerLiteral& integerLiteral = static_cast<hir::HIRIntegerLiteral&>( *hirExpression );
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantInteger );
				constantInstruction.integerConstantValue = integerLiteral.integerValue;
				constantInstruction.operandType = integerLiteral.resolvedType;
				constantInstruction.sourceLocation = integerLiteral.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_const_int", integerLiteral.resolvedType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			case hir::HIRNodeKind::FloatLiteral: {
				hir::HIRFloatLiteral& floatLiteral = static_cast<hir::HIRFloatLiteral&>( *hirExpression );
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantFloat );
				constantInstruction.floatConstantValue = floatLiteral.floatValue;
				constantInstruction.operandType = floatLiteral.resolvedType;
				constantInstruction.sourceLocation = floatLiteral.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_const_float", floatLiteral.resolvedType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			case hir::HIRNodeKind::BooleanLiteral: {
				hir::HIRBooleanLiteral& boolLiteral = static_cast<hir::HIRBooleanLiteral&>( *hirExpression );
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantBoolean );
				constantInstruction.booleanConstantValue = boolLiteral.booleanValue;
				constantInstruction.operandType = boolLiteral.resolvedType;
				constantInstruction.sourceLocation = boolLiteral.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_const_bool", boolLiteral.resolvedType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			case hir::HIRNodeKind::StringLiteral: {
				hir::HIRStringLiteral& stringLiteral = static_cast<hir::HIRStringLiteral&>( *hirExpression );
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantString );
				constantInstruction.stringConstantValue = stringLiteral.stringValue;
				constantInstruction.operandType = stringLiteral.resolvedType;
				constantInstruction.sourceLocation = stringLiteral.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_const_str", stringLiteral.resolvedType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			case hir::HIRNodeKind::RegexLiteral: {
				hir::HIRRegexLiteral& regexLiteral = static_cast<hir::HIRRegexLiteral&>( *hirExpression );
				semantic::TypeSharedPointer regexType = regexLiteral.resolvedType;
				if( regexType == nullptr && this->typeRegistry != nullptr ) {
					regexType = this->typeRegistry->lookupType( semantic::qualname::classes::regexp::Qualified );
					if( regexType == nullptr ) {
						regexType = this->typeRegistry->lookupType( semantic::qualname::classes::regexp::Name );
					}
				}
				if( regexType == nullptr ) {
					this->diagnosticEngine.error(
						regexLiteral.sourceLocation,
						"regex literal requires type \"uranite.regexp.regexp.RegExp\"; import it with \"from uranite.regexp.regexp import RegExp\""
					);
					return INVALID_VARIABLE_IDENTIFIER;
				}
				semantic::TypeSharedPointer stringType = this->typeRegistry != nullptr ? this->typeRegistry->getString() : nullptr;
				std::vector<std::pair<std::string, hir::HIRNodeSharedPointer>> constructorArguments;
				constructorArguments.push_back( { semantic::qualname::fields::Other, std::make_shared<hir::HIRStringLiteral>( regexLiteral.patternValue, stringType, regexLiteral.sourceLocation ) } );
				constructorArguments.push_back( { semantic::qualname::fields::Other, std::make_shared<hir::HIRStringLiteral>( regexLiteral.flagsValue, stringType, regexLiteral.sourceLocation ) } );
				hir::HIRConstruct regexConstruct( regexType, std::move( constructorArguments ), regexLiteral.sourceLocation );
				return this->lowerConstruct( regexConstruct );
			}
			case hir::HIRNodeKind::CharLiteral: {
				hir::HIRCharLiteral& charLiteral = static_cast<hir::HIRCharLiteral&>( *hirExpression );
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantChar );
				constantInstruction.charConstantValue = charLiteral.charValue;
				constantInstruction.operandType = charLiteral.resolvedType;
				constantInstruction.sourceLocation = charLiteral.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_const_char", charLiteral.resolvedType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			case hir::HIRNodeKind::NoneLiteral: {
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantNone );
				constantInstruction.operandType = hirExpression->resolvedType;
				constantInstruction.sourceLocation = hirExpression->sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_const_none", hirExpression->resolvedType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			case hir::HIRNodeKind::Identifier: {
				hir::HIRIdentifier& identifier = static_cast<hir::HIRIdentifier&>( *hirExpression );
				std::unordered_map<std::string, MIRVariableIdentifier>::iterator variableLookup = this->variableNameMap.find( identifier.identifierName );
				if( variableLookup == this->variableNameMap.end() ) {
					MIRVariableIdentifier implicitFieldAddress = this->lowerImplicitFieldAddress(
						identifier.identifierName, identifier.resolvedType, identifier.sourceLocation
					);
					if( implicitFieldAddress != INVALID_VARIABLE_IDENTIFIER ) {
						MIRInstruction fieldLoad( MIRInstructionKind::LoadVariable );
						fieldLoad.sourceOperands.push_back( implicitFieldAddress );
						fieldLoad.operandType = identifier.resolvedType;
						fieldLoad.sourceLocation = identifier.sourceLocation;
						fieldLoad.destinationVariable = this->currentFunction->allocateVariable(
							identifier.identifierName, identifier.resolvedType, false
						);
						return this->emitInstruction( fieldLoad );
					}
					std::unordered_map<std::string, MIRModuleConstant>::iterator constantLookup = this->currentModule->moduleConstants.find( identifier.identifierName );
					if( constantLookup != this->currentModule->moduleConstants.end() ) {
						MIRModuleConstant& moduleConstant = constantLookup->second;
						MIRInstruction constantInstruction( MIRInstructionKind::ConstantInteger );
						if( moduleConstant.kind == MIRModuleConstant::Integer ) {
							constantInstruction.instructionKind = MIRInstructionKind::ConstantInteger;
							constantInstruction.integerConstantValue = moduleConstant.integerValue;
						}
						else if( moduleConstant.kind == MIRModuleConstant::Float ) {
							constantInstruction.instructionKind = MIRInstructionKind::ConstantFloat;
							constantInstruction.floatConstantValue = moduleConstant.floatValue;
						}
						else if( moduleConstant.kind == MIRModuleConstant::Boolean ) {
							constantInstruction.instructionKind = MIRInstructionKind::ConstantBoolean;
							constantInstruction.booleanConstantValue = moduleConstant.booleanValue;
						}
						else if( moduleConstant.kind == MIRModuleConstant::String ) {
							constantInstruction.instructionKind = MIRInstructionKind::ConstantString;
							constantInstruction.stringConstantValue = moduleConstant.stringValue;
						}
						constantInstruction.operandType = identifier.resolvedType;
						constantInstruction.sourceLocation = identifier.sourceLocation;
						MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
							identifier.identifierName, identifier.resolvedType, false
						);
						constantInstruction.destinationVariable = resultVariable;
						return this->emitInstruction( constantInstruction );
					}
					std::unordered_map<std::string, MIRGlobalVariable>::iterator globalLookup = this->currentModule->globalVariables.find( identifier.identifierName );
					if( globalLookup != this->currentModule->globalVariables.end() ) {
						MIRInstruction loadInstruction( MIRInstructionKind::LoadVariable );
						loadInstruction.calledFunctionQualifiedName = fmt::format( "@{}", identifier.identifierName );
						loadInstruction.operandType = identifier.resolvedType;
						loadInstruction.sourceLocation = identifier.sourceLocation;
						MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
							identifier.identifierName, identifier.resolvedType, false
						);
						loadInstruction.destinationVariable = resultVariable;
						return this->emitInstruction( loadInstruction );
					}
					if( this->isResolvableIdentifierName( identifier.identifierName ) == false ) {
						this->diagnosticEngine.emit( diagnostic::Level::NameError, identifier.sourceLocation, fmt::format( "undefined identifier \"{}\"", identifier.identifierName ) );
						return INVALID_VARIABLE_IDENTIFIER;
					}
				}
				if( variableLookup == this->variableNameMap.end() && identifier.resolvedType != nullptr &&
					identifier.resolvedType->kind == semantic::Type::Kind::Callable ) {
					return this->lowerFunctionSymbolToCallable( identifier.identifierName, identifier.resolvedType, identifier.sourceLocation );
				}
				MIRInstruction loadInstruction( MIRInstructionKind::LoadVariable );
				loadInstruction.calledFunctionQualifiedName = identifier.identifierName;
				semantic::TypeSharedPointer resolvedType = identifier.resolvedType;
				if( variableLookup != this->variableNameMap.end() ) {
					loadInstruction.sourceOperands.push_back( variableLookup->second );
					if( resolvedType == nullptr ) {
						MIRVariableIdentifier sourceVariableId = variableLookup->second;
						if( this->currentFunction->variableDescriptorTable.count( sourceVariableId ) > 0 ) {
							resolvedType = this->currentFunction->variableDescriptorTable[sourceVariableId].variableType;
						}
					}
				}
				loadInstruction.operandType = resolvedType;
				loadInstruction.sourceLocation = identifier.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
					identifier.identifierName, resolvedType, false
				);
				loadInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( loadInstruction );
			}
			case hir::HIRNodeKind::SelfReference: {
				MIRInstruction loadInstruction( MIRInstructionKind::LoadVariable );
				loadInstruction.calledFunctionQualifiedName = semantic::qualname::identifier::Self;
				semantic::TypeSharedPointer selfResolvedType = hirExpression->resolvedType;
				std::unordered_map<std::string, MIRVariableIdentifier>::iterator selfLookup = this->variableNameMap.find( semantic::qualname::identifier::Self );
				if( selfLookup != this->variableNameMap.end() ) {
					loadInstruction.sourceOperands.push_back( selfLookup->second );
					if( selfResolvedType == nullptr ) {
						MIRVariableIdentifier selfSourceId = selfLookup->second;
						if( this->currentFunction->variableDescriptorTable.count( selfSourceId ) > 0 ) {
							selfResolvedType = this->currentFunction->variableDescriptorTable[selfSourceId].variableType;
						}
					}
				}
				loadInstruction.operandType = selfResolvedType;
				loadInstruction.sourceLocation = hirExpression->sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( semantic::qualname::identifier::Self, selfResolvedType, false );
				loadInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( loadInstruction );
			}
			case hir::HIRNodeKind::BinaryOperation: {
				hir::HIRBinaryOperation& binaryOp = static_cast<hir::HIRBinaryOperation&>( *hirExpression );
				return this->lowerBinaryOperation( binaryOp );
			}
			case hir::HIRNodeKind::UnaryOperation: {
				hir::HIRUnaryOperation& unaryOp = static_cast<hir::HIRUnaryOperation&>( *hirExpression );
				return this->lowerUnaryOperation( unaryOp );
			}
			case hir::HIRNodeKind::FunctionCall: {
				hir::HIRFunctionCall& callExpression = static_cast<hir::HIRFunctionCall&>( *hirExpression );
				return this->lowerFunctionCall( callExpression );
			}
			case hir::HIRNodeKind::MethodCall: {
				hir::HIRMethodCall& methodCall = static_cast<hir::HIRMethodCall&>( *hirExpression );
				return this->lowerMethodCall( methodCall );
			}
			case hir::HIRNodeKind::FieldAccess: {
				hir::HIRFieldAccess& fieldAccess = static_cast<hir::HIRFieldAccess&>( *hirExpression );
				return this->lowerFieldAccess( fieldAccess );
			}
			case hir::HIRNodeKind::IndexAccess: {
				hir::HIRIndexAccess& indexAccess = static_cast<hir::HIRIndexAccess&>( *hirExpression );
				return this->lowerIndexAccess( indexAccess );
			}
			case hir::HIRNodeKind::Construct: {
				hir::HIRConstruct& construct = static_cast<hir::HIRConstruct&>( *hirExpression );
				return this->lowerConstruct( construct );
			}
			case hir::HIRNodeKind::Cast: {
				hir::HIRCast& castNode = static_cast<hir::HIRCast&>( *hirExpression );
				if( castNode.targetCastType != nullptr && castNode.targetCastType->kind == semantic::Type::Kind::Callable &&
					castNode.sourceExpression != nullptr && castNode.sourceExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
					hir::HIRIdentifier& castIdentifier = static_cast<hir::HIRIdentifier&>( *castNode.sourceExpression );
					if( this->variableNameMap.count( castIdentifier.identifierName ) == 0 &&
						this->currentModule->globalVariables.count( castIdentifier.identifierName ) == 0 &&
						this->isResolvableIdentifierName( castIdentifier.identifierName ) ) {
						return this->lowerFunctionSymbolToCallable( castIdentifier.identifierName, castNode.targetCastType, castNode.sourceLocation );
					}
				}
				MIRVariableIdentifier sourceVariable = this->lowerExpression( castNode.sourceExpression );
				MIRInstruction castInstruction( MIRInstructionKind::CastType );
				castInstruction.sourceOperands.push_back( sourceVariable );
				castInstruction.castTargetType = castNode.targetCastType;
				castInstruction.operandType = castNode.resolvedType;
				castInstruction.sourceLocation = castNode.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_cast", castNode.resolvedType, false );
				castInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( castInstruction );
			}
			case hir::HIRNodeKind::BoxUnion: {
				hir::HIRBoxUnion& boxNode = static_cast<hir::HIRBoxUnion&>( *hirExpression );
				MIRVariableIdentifier sourceVariable = this->lowerExpression( boxNode.sourceExpression );
				MIRInstruction boxInstruction( MIRInstructionKind::BoxUnion );
				boxInstruction.sourceOperands.push_back( sourceVariable );
				boxInstruction.castTargetType = boxNode.targetUnionType;
				boxInstruction.operandType = boxNode.sourceType;
				boxInstruction.integerConstantValue = static_cast<int64_t>( boxNode.variantIndex );
				boxInstruction.sourceLocation = boxNode.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_union", boxNode.targetUnionType, false );
				boxInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( boxInstruction );
			}
			case hir::HIRNodeKind::Reference: {
				hir::HIRReference& refNode = static_cast<hir::HIRReference&>( *hirExpression );
				MIRVariableIdentifier targetVariable = INVALID_VARIABLE_IDENTIFIER;
				if( refNode.targetExpression != nullptr && refNode.targetExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
					hir::HIRIdentifier& ident = static_cast<hir::HIRIdentifier&>( *refNode.targetExpression );
					std::unordered_map<std::string, MIRVariableIdentifier>::iterator variableLookup = this->variableNameMap.find( ident.identifierName );
					if( variableLookup != this->variableNameMap.end() ) {
						targetVariable = variableLookup->second;
					}
				}
				if( targetVariable == INVALID_VARIABLE_IDENTIFIER ) {
					targetVariable = this->lowerExpression( refNode.targetExpression );
				}
				MIRInstruction refInstruction( MIRInstructionKind::TakeReference );
				refInstruction.sourceOperands.push_back( targetVariable );
				refInstruction.operandType = refNode.resolvedType;
				refInstruction.sourceLocation = refNode.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_ref", refNode.resolvedType, false );
				refInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( refInstruction );
			}
			case hir::HIRNodeKind::Dereference: {
				hir::HIRDereference& derefNode = static_cast<hir::HIRDereference&>( *hirExpression );
				MIRVariableIdentifier targetVariable = this->lowerExpression( derefNode.targetExpression );
				MIRInstruction derefInstruction( MIRInstructionKind::DereferencePointer );
				derefInstruction.sourceOperands.push_back( targetVariable );
				derefInstruction.operandType = derefNode.resolvedType;
				derefInstruction.sourceLocation = derefNode.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_deref", derefNode.resolvedType, false );
				derefInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( derefInstruction );
			}
			case hir::HIRNodeKind::MoveTransfer: {
				hir::HIRMoveTransfer& moveNode = static_cast<hir::HIRMoveTransfer&>( *hirExpression );
				MIRVariableIdentifier sourceVariable = this->lowerExpression( moveNode.movedExpression );
				MIRInstruction moveInstruction( MIRInstructionKind::MoveValue );
				moveInstruction.sourceOperands.push_back( sourceVariable );
				moveInstruction.operandType = moveNode.resolvedType;
				moveInstruction.sourceLocation = moveNode.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_moved", moveNode.resolvedType, false );
				moveInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( moveInstruction );
			}
			case hir::HIRNodeKind::AddressOf: {
				hir::HIRAddressOf& addrNode = static_cast<hir::HIRAddressOf&>( *hirExpression );
				if( addrNode.resolvedType != nullptr && addrNode.resolvedType->kind == semantic::Type::Kind::Callable &&
					addrNode.targetExpression != nullptr && addrNode.targetExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
					hir::HIRIdentifier& addrIdentifier = static_cast<hir::HIRIdentifier&>( *addrNode.targetExpression );
					if( this->variableNameMap.count( addrIdentifier.identifierName ) == 0 &&
						this->currentModule->globalVariables.count( addrIdentifier.identifierName ) == 0 &&
						this->isResolvableIdentifierName( addrIdentifier.identifierName ) ) {
						return this->lowerFunctionSymbolToCallable( addrIdentifier.identifierName, addrNode.resolvedType, addrNode.sourceLocation );
					}
				}
				MIRVariableIdentifier targetVariable = INVALID_VARIABLE_IDENTIFIER;
				if( addrNode.targetExpression != nullptr && addrNode.targetExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
					hir::HIRIdentifier& ident = static_cast<hir::HIRIdentifier&>( *addrNode.targetExpression );
					std::unordered_map<std::string, MIRVariableIdentifier>::iterator variableLookup = this->variableNameMap.find( ident.identifierName );
					if( variableLookup != this->variableNameMap.end() ) {
						targetVariable = variableLookup->second;
					}
				}
				if( targetVariable == INVALID_VARIABLE_IDENTIFIER ) {
					targetVariable = this->lowerExpression( addrNode.targetExpression );
				}
				MIRInstruction addrInstruction( MIRInstructionKind::AddressOf );
				addrInstruction.sourceOperands.push_back( targetVariable );
				addrInstruction.operandType = addrNode.resolvedType;
				addrInstruction.sourceLocation = addrNode.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_addr", addrNode.resolvedType, false );
				addrInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( addrInstruction );
			}
			case hir::HIRNodeKind::InstanceOf: {
				hir::HIRInstanceOf& instanceNode = static_cast<hir::HIRInstanceOf&>( *hirExpression );
				MIRVariableIdentifier checkedVariable = this->lowerExpression( instanceNode.checkedExpression );
				MIRInstruction checkInstruction( MIRInstructionKind::InstanceOfCheck );
				checkInstruction.sourceOperands.push_back( checkedVariable );
				checkInstruction.operandType = instanceNode.checkedType;
				checkInstruction.sourceLocation = instanceNode.sourceLocation;
				semantic::TypeSharedPointer boolType = std::make_shared<semantic::Type>( semantic::Type::Kind::Bool, semantic::qualname::classes::boolean::Name );
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_instanceof", boolType, false );
				checkInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( checkInstruction );
			}
			case hir::HIRNodeKind::SubclassOf: {
				hir::HIRSubclassOf& subclassNode = static_cast<hir::HIRSubclassOf&>( *hirExpression );
				bool isSubclassResult = false;
				if( subclassNode.childType != nullptr && subclassNode.parentType != nullptr ) {
					std::string parentQualifiedName = subclassNode.parentType->qualified.empty() == false
						? subclassNode.parentType->qualified 
						: subclassNode.parentType->name;
					size_t parentGenericPosition = parentQualifiedName.find( '<' );
					if( parentGenericPosition != std::string::npos ) {
						parentQualifiedName = parentQualifiedName.substr( 0, parentGenericPosition );
					}
					semantic::TypeSharedPointer childType = subclassNode.childType;
					if( childType->kind == semantic::Type::Kind::Optional ) {
						semantic::OptionalType* optionalType = static_cast<semantic::OptionalType*>( childType.get() );
						childType = optionalType->inner;
					}
					if( childType != nullptr && childType->kind == semantic::Type::Kind::Union ) {
						semantic::UnionType* unionType = static_cast<semantic::UnionType*>( childType.get() );
						bool allMatch = unionType->types.empty() == false;
						for( const semantic::TypeSharedPointer& memberType : unionType->types ) {
							if( memberType == nullptr ) {
								allMatch = false;
								break;
							}
							semantic::TypeSharedPointer currentType = memberType;
							bool memberMatch = false;
							while( currentType != nullptr && currentType->kind == semantic::Type::Kind::Class ) {
								std::string currentQualifiedName = currentType->qualified.empty() == false
									? currentType->qualified 
									: currentType->name;
								size_t currentGenericPosition = currentQualifiedName.find( '<' );
								if( currentGenericPosition != std::string::npos ) {
									currentQualifiedName = currentQualifiedName.substr( 0, currentGenericPosition );
								}
								if( currentQualifiedName == parentQualifiedName ) {
									memberMatch = true;
									break;
								}
								std::shared_ptr<semantic::ClassType> currentClassType = std::static_pointer_cast<semantic::ClassType>( currentType );
								currentType = currentClassType->baseClass;
							}
							if( memberMatch == false ) {
								allMatch = false;
								break;
							}
						}
						isSubclassResult = allMatch;
					}
					else {
						semantic::TypeSharedPointer currentType = childType;
						while( currentType != nullptr && currentType->kind == semantic::Type::Kind::Class ) {
							std::string currentQualifiedName = currentType->qualified.empty() == false
								? currentType->qualified 
								: currentType->name;
							size_t currentGenericPosition = currentQualifiedName.find( '<' );
							if( currentGenericPosition != std::string::npos ) {
								currentQualifiedName = currentQualifiedName.substr( 0, currentGenericPosition );
							}
							if( currentQualifiedName == parentQualifiedName ) {
								isSubclassResult = true;
								break;
							}
							std::shared_ptr<semantic::ClassType> currentClassType = std::static_pointer_cast<semantic::ClassType>( currentType );
							currentType = currentClassType->baseClass;
						}
					}
				}
				semantic::TypeSharedPointer boolType = std::make_shared<semantic::Type>( semantic::Type::Kind::Bool, semantic::qualname::classes::boolean::Name );
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantBoolean );
				constantInstruction.booleanConstantValue = isSubclassResult;
				constantInstruction.operandType = boolType;
				constantInstruction.sourceLocation = subclassNode.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_subclassof", boolType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			case hir::HIRNodeKind::MatchExpression: {
				hir::HIRMatchExpression& matchExpression = static_cast<hir::HIRMatchExpression&>( *hirExpression );
				MIRVariableIdentifier subjectVariable = this->lowerExpression( matchExpression.matchSubject );
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_match_result", matchExpression.resolvedType, true );
				MIRInstruction allocateResult( MIRInstructionKind::AllocateLocal );
				allocateResult.destinationVariable = resultVariable;
				allocateResult.operandType = matchExpression.resolvedType;
				this->emitInstruction( allocateResult );
				std::shared_ptr<MIRBasicBlock> mergeBlock = this->currentFunction->createBasicBlock( "match.merge" );
				size_t armCount = matchExpression.matchPatterns.size();
				for( size_t armIndex = 0; armIndex < armCount; armIndex++ ) {
					MIRVariableIdentifier patternVariable = this->lowerExpression( matchExpression.matchPatterns[armIndex] );
					MIRInstruction compareInstruction( MIRInstructionKind::CompareEqual );
					MIRVariableIdentifier compareResult = this->currentFunction->allocateVariable( "_match_cmp", nullptr, false );
					compareInstruction.destinationVariable = compareResult;
					compareInstruction.sourceOperands.push_back( subjectVariable );
					compareInstruction.sourceOperands.push_back( patternVariable );
					this->emitInstruction( compareInstruction );
					std::shared_ptr<MIRBasicBlock> armBlock = this->currentFunction->createBasicBlock( fmt::format( "match.arm.{}", armIndex ) );
					std::shared_ptr<MIRBasicBlock> nextBlock = this->currentFunction->createBasicBlock( fmt::format( "match.next.{}", armIndex ) );
					MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
					branchInstruction.sourceOperands.push_back( compareResult );
					branchInstruction.trueBranchTarget = armBlock->blockIdentifier;
					branchInstruction.falseBranchTarget = nextBlock->blockIdentifier;
					this->emitTerminator( branchInstruction );
					this->switchToBlock( armBlock );
					MIRVariableIdentifier armValue = this->lowerExpression( matchExpression.matchValues[armIndex] );
					MIRInstruction storeArm( MIRInstructionKind::StoreVariable );
					storeArm.destinationVariable = resultVariable;
					storeArm.sourceOperands.push_back( armValue );
					this->emitInstruction( storeArm );
					MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
					jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
					this->emitTerminator( jumpToMerge );
					this->switchToBlock( nextBlock );
				}
				if( matchExpression.matchDefaultValue != nullptr ) {
					MIRVariableIdentifier defaultValue = this->lowerExpression( matchExpression.matchDefaultValue );
					MIRInstruction storeDefault( MIRInstructionKind::StoreVariable );
					storeDefault.destinationVariable = resultVariable;
					storeDefault.sourceOperands.push_back( defaultValue );
					this->emitInstruction( storeDefault );
				}
				if( this->currentBlock->isTerminated == false ) {
					MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
					jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
					this->emitTerminator( jumpToMerge );
				}
				this->switchToBlock( mergeBlock );
				MIRInstruction loadResult( MIRInstructionKind::LoadVariable );
				loadResult.sourceOperands.push_back( resultVariable );
				loadResult.operandType = matchExpression.resolvedType;
				MIRVariableIdentifier loadedResult = this->currentFunction->allocateVariable( "_match_loaded", matchExpression.resolvedType, false );
				loadResult.destinationVariable = loadedResult;
				return this->emitInstruction( loadResult );
			}
			case hir::HIRNodeKind::Lambda: {
				hir::HIRLambda& hirLambda = static_cast<hir::HIRLambda&>( *hirExpression );
				std::string lambdaName = fmt::format( "_UR_lambda_{}", this->lambdaCounter++ );
				std::unordered_set<std::string> boundNames;
				for( const hir::HIRParameterDescriptor& paramDescriptor : hirLambda.parameterDescriptors ) {
					boundNames.insert( paramDescriptor.parameterName );
				}
				std::vector<std::string> capturedNames;
				std::unordered_set<std::string> seenCaptures;
				std::function<void( const hir::HIRNodeSharedPointer& )> collectFreeVars = [&]( const hir::HIRNodeSharedPointer& node ) {
					if( node == nullptr ) {
						return;
					}
					switch( node->nodeKind ) {
						case hir::HIRNodeKind::Identifier: {
							hir::HIRIdentifier& ident = static_cast<hir::HIRIdentifier&>( *node );
							if( boundNames.count( ident.identifierName ) == 0 &&
								this->variableNameMap.count( ident.identifierName ) > 0 &&
								seenCaptures.count( ident.identifierName ) == 0 ) {
								capturedNames.push_back( ident.identifierName );
								seenCaptures.insert( ident.identifierName );
							}
							break;
						}
						case hir::HIRNodeKind::BinaryOperation: {
							hir::HIRBinaryOperation& binOp = static_cast<hir::HIRBinaryOperation&>( *node );
							collectFreeVars( binOp.leftOperand );
							collectFreeVars( binOp.rightOperand );
							break;
						}
						case hir::HIRNodeKind::UnaryOperation: {
							hir::HIRUnaryOperation& unOp = static_cast<hir::HIRUnaryOperation&>( *node );
							collectFreeVars( unOp.operandExpression );
							break;
						}
						case hir::HIRNodeKind::FunctionCall: {
							hir::HIRFunctionCall& call = static_cast<hir::HIRFunctionCall&>( *node );
							for( const hir::HIRNodeSharedPointer& arg : call.callArguments ) {
								collectFreeVars( arg );
							}
							break;
						}
						case hir::HIRNodeKind::MethodCall: {
							hir::HIRMethodCall& methodCall = static_cast<hir::HIRMethodCall&>( *node );
							collectFreeVars( methodCall.receiverObject );
							for( const hir::HIRNodeSharedPointer& arg : methodCall.callArguments ) {
								collectFreeVars( arg );
							}
							break;
						}
						case hir::HIRNodeKind::Return: {
							hir::HIRReturn& ret = static_cast<hir::HIRReturn&>( *node );
							if( ret.returnValueExpression != nullptr ) {
								collectFreeVars( ret.returnValueExpression );
							}
							break;
						}
						case hir::HIRNodeKind::Block: {
							hir::HIRBlock& block = static_cast<hir::HIRBlock&>( *node );
							for( const hir::HIRNodeSharedPointer& stmt : block.blockStatements ) {
								collectFreeVars( stmt );
							}
							break;
						}
						case hir::HIRNodeKind::ExpressionStatement: {
							hir::HIRExpressionStatement& exprStmt = static_cast<hir::HIRExpressionStatement&>( *node );
							collectFreeVars( exprStmt.expression );
							break;
						}
						case hir::HIRNodeKind::FieldAccess: {
							hir::HIRFieldAccess& fieldAccess = static_cast<hir::HIRFieldAccess&>( *node );
							collectFreeVars( fieldAccess.objectExpression );
							break;
						}
						case hir::HIRNodeKind::IndexAccess: {
							hir::HIRIndexAccess& indexAccess = static_cast<hir::HIRIndexAccess&>( *node );
							collectFreeVars( indexAccess.objectExpression );
							collectFreeVars( indexAccess.indexExpression );
							break;
						}
						case hir::HIRNodeKind::Cast: {
							hir::HIRCast& cast = static_cast<hir::HIRCast&>( *node );
							collectFreeVars( cast.sourceExpression );
							break;
						}
						default: break;
					}
				};
				if( hirLambda.lambdaBody != nullptr ) {
					for( const hir::HIRNodeSharedPointer& stmt : hirLambda.lambdaBody->blockStatements ) {
						collectFreeVars( stmt );
					}
				}
				std::shared_ptr<MIRFunctionDefinition> savedFunction = this->currentFunction;
				std::shared_ptr<MIRBasicBlock> savedBlock = this->currentBlock;
				std::unordered_map<std::string, MIRVariableIdentifier> savedVariableNameMap = this->variableNameMap;
				std::string savedClassName = this->currentClassName;
				std::string savedParentClassName = this->currentParentClassName;
				MIRInstructionIdentifier savedNextInstruction = this->nextInstructionIdentifier;
				std::shared_ptr<MIRFunctionDefinition> lambdaFunction = std::make_shared<MIRFunctionDefinition>();
				lambdaFunction->functionName = lambdaName;
				lambdaFunction->returnTypeDescriptor = hirLambda.returnTypeDescriptor;
				if( lambdaFunction->returnTypeDescriptor == nullptr && hirLambda.resolvedType != nullptr &&
					hirLambda.resolvedType->kind == semantic::Type::Kind::Function ) {
					semantic::FunctionType* funcType = static_cast<semantic::FunctionType*>( hirLambda.resolvedType.get() );
					if( funcType->returnType != nullptr ) {
						lambdaFunction->returnTypeDescriptor = funcType->returnType;
					}
				}
				if( lambdaFunction->returnTypeDescriptor == nullptr ) {
					semantic::TypeSharedPointer fallbackReturnType = std::make_shared<semantic::IntegerType>( 64, true );
					fallbackReturnType->name = semantic::qualname::classes::i64::Name;
					fallbackReturnType->qualified = semantic::qualname::classes::i64::Qualified;
					lambdaFunction->returnTypeDescriptor = fallbackReturnType;
				}
				lambdaFunction->sourceLocation = hirLambda.sourceLocation;
				this->currentFunction = lambdaFunction;
				this->nextInstructionIdentifier = 0;
				this->variableNameMap.clear();
				this->currentClassName = "";
				this->currentParentClassName = "";
				std::shared_ptr<MIRBasicBlock> lambdaEntry = lambdaFunction->createBasicBlock( "entry" );
				this->switchToBlock( lambdaEntry );
				lambdaFunction->entryBlockIdentifier = lambdaEntry->blockIdentifier;
				for( const hir::HIRParameterDescriptor& paramDescriptor : hirLambda.parameterDescriptors ) {
					MIRVariableIdentifier paramVariable = lambdaFunction->allocateVariable(
						paramDescriptor.parameterName, paramDescriptor.parameterType, paramDescriptor.isMutableParameter
					);
					lambdaFunction->variableDescriptorTable[paramVariable].isParameterVariable = true;
					lambdaFunction->parameterVariableIdentifiers.push_back( paramVariable );
					this->variableNameMap[paramDescriptor.parameterName] = paramVariable;
				}
				semantic::TypeSharedPointer environmentPointerType = std::make_shared<semantic::Type>( semantic::Type::Kind::Pointer, "ptr" );
				semantic::TypeSharedPointer slotIndexType = std::make_shared<semantic::IntegerType>( 64, true );
				MIRVariableIdentifier environmentParam = lambdaFunction->allocateVariable( "__env", environmentPointerType, false );
				lambdaFunction->variableDescriptorTable[environmentParam].isParameterVariable = true;
				lambdaFunction->parameterVariableIdentifiers.push_back( environmentParam );
				for( size_t captureIndex = 0; captureIndex < capturedNames.size(); captureIndex++ ) {
					const std::string& captureName = capturedNames[captureIndex];
					MIRVariableDescriptor* outerDescriptor = nullptr;
					MIRVariableIdentifier outerVariable = savedVariableNameMap[captureName];
					if( savedFunction->variableDescriptorTable.count( outerVariable ) > 0 ) {
						outerDescriptor = &savedFunction->variableDescriptorTable[outerVariable];
					}
					semantic::TypeSharedPointer captureType = ( outerDescriptor != nullptr && outerDescriptor->variableType != nullptr )
						? outerDescriptor->variableType : slotIndexType;
					MIRVariableIdentifier slotIndexVariable = lambdaFunction->allocateVariable(
						fmt::format( "cap.index.{}", captureName ), slotIndexType, false
					);
					MIRInstruction slotIndexInstruction( MIRInstructionKind::ConstantInteger );
					slotIndexInstruction.integerConstantValue = static_cast<uint64_t>( captureIndex );
					slotIndexInstruction.operandType = slotIndexType;
					slotIndexInstruction.destinationVariable = slotIndexVariable;
					this->emitInstruction( slotIndexInstruction );
					MIRVariableIdentifier slotAddressVariable = lambdaFunction->allocateVariable(
						fmt::format( "cap.slot.{}", captureName ), environmentPointerType, false
					);
					MIRInstruction slotAddressInstruction( MIRInstructionKind::ComputeIndexAddress );
					slotAddressInstruction.sourceOperands.push_back( environmentParam );
					slotAddressInstruction.sourceOperands.push_back( slotIndexVariable );
					slotAddressInstruction.operandType = slotIndexType;
					slotAddressInstruction.destinationVariable = slotAddressVariable;
					this->emitInstruction( slotAddressInstruction );
					MIRVariableIdentifier loadedSlotVariable = lambdaFunction->allocateVariable(
						fmt::format( "__env.unpack.{}.slot", captureName ), slotIndexType, false
					);
					MIRInstruction loadedSlotInstruction( MIRInstructionKind::DereferencePointer );
					loadedSlotInstruction.sourceOperands.push_back( slotAddressVariable );
					loadedSlotInstruction.operandType = slotIndexType;
					loadedSlotInstruction.destinationVariable = loadedSlotVariable;
					this->emitInstruction( loadedSlotInstruction );
					MIRVariableIdentifier captureVariable = lambdaFunction->allocateVariable(
						fmt::format( "__env.unpack.{}", captureName ), captureType, false
					);
					MIRInstruction captureCastInstruction( MIRInstructionKind::CastType );
					captureCastInstruction.sourceOperands.push_back( loadedSlotVariable );
					captureCastInstruction.castTargetType = captureType;
					captureCastInstruction.operandType = captureType;
					captureCastInstruction.destinationVariable = captureVariable;
					this->emitInstruction( captureCastInstruction );
					this->variableNameMap[captureName] = captureVariable;
				}
				if( hirLambda.lambdaBody != nullptr ) {
					this->lowerBlock( *hirLambda.lambdaBody );
				}
				this->ensureBlockTerminated();
				this->currentModule->functionDefinitions.push_back( lambdaFunction );

				this->currentFunction = savedFunction;
				this->currentBlock = savedBlock;
				this->variableNameMap = savedVariableNameMap;
				this->currentClassName = savedClassName;
				this->currentParentClassName = savedParentClassName;
				this->nextInstructionIdentifier = savedNextInstruction;

				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
					"_lambda_ptr", hirLambda.resolvedType, false
				);
				MIRInstruction makeClosureInstruction( MIRInstructionKind::MakeClosure );
				makeClosureInstruction.destinationVariable = resultVariable;
				makeClosureInstruction.calledFunctionQualifiedName = lambdaName;
				makeClosureInstruction.operandType = hirLambda.resolvedType;
				for( const std::string& captureName : capturedNames ) {
					makeClosureInstruction.sourceOperands.push_back( this->variableNameMap[captureName] );
				}
				return this->emitInstruction( makeClosureInstruction );
			}
			case hir::HIRNodeKind::MethodReference: {
				hir::HIRMethodReference& methodReference = static_cast<hir::HIRMethodReference&>( *hirExpression );
				semantic::TypeSharedPointer ownerType = this->typeRegistry != nullptr ? this->typeRegistry->lookupType( methodReference.ownerQualifiedName ) : nullptr;
				if( ownerType == nullptr && this->typeRegistry != nullptr ) {
					std::string shortOwner = methodReference.ownerQualifiedName;
					size_t dotPosition = shortOwner.rfind( '.' );
					if( dotPosition != std::string::npos ) {
						shortOwner = shortOwner.substr( dotPosition + 1 );
					}
					ownerType = this->typeRegistry->lookupType( shortOwner );
				}
				semantic::MethodInfo* methodInfo = nullptr;
				if( ownerType != nullptr ) {
					std::vector<semantic::MethodInfo*> methodCandidates;
					if( ownerType->kind == semantic::Type::Kind::Class ) {
						semantic::ClassTypeSharedPointer classWalker = std::static_pointer_cast<semantic::ClassType>( ownerType );
						while( classWalker != nullptr && methodCandidates.empty() ) {
							methodCandidates = classWalker->findAllMethods( methodReference.methodName );
							classWalker = ( classWalker->baseClass != nullptr && classWalker->baseClass->kind == semantic::Type::Kind::Class )
								? std::static_pointer_cast<semantic::ClassType>( classWalker->baseClass ) : nullptr;
						}
					}
					else if( ownerType->kind == semantic::Type::Kind::Struct ) {
						methodCandidates = std::static_pointer_cast<semantic::StructType>( ownerType )->findAllMethods( methodReference.methodName );
					}
					else if( ownerType->kind == semantic::Type::Kind::Enum ) {
						methodCandidates = std::static_pointer_cast<semantic::EnumType>( ownerType )->findAllMethods( methodReference.methodName );
					}
					else if( ownerType->kind == semantic::Type::Kind::Interface ) {
						semantic::InterfaceTypeSharedPointer ownerInterface = std::static_pointer_cast<semantic::InterfaceType>( ownerType );
						std::vector<semantic::InterfaceType*> interfacesToCheck;
						interfacesToCheck.push_back( ownerInterface.get() );
						while( interfacesToCheck.empty() == false ) {
							semantic::InterfaceType* currentInterface = interfacesToCheck.back();
							interfacesToCheck.pop_back();
							std::vector<semantic::MethodInfo*> interfaceMethods = currentInterface->findAllMethods( methodReference.methodName );
							methodCandidates.insert( methodCandidates.end(), interfaceMethods.begin(), interfaceMethods.end() );
							for( semantic::TypeSharedPointer& parentInterface : currentInterface->parentInterfaces ) {
								if( parentInterface != nullptr && parentInterface->kind == semantic::Type::Kind::Interface ) {
									interfacesToCheck.push_back( std::static_pointer_cast<semantic::InterfaceType>( parentInterface ).get() );
								}
							}
						}
					}
					for( semantic::MethodInfo* candidate : methodCandidates ) {
						if( methodReference.methodSignature != nullptr && candidate->type == methodReference.methodSignature ) {
							methodInfo = candidate;
							break;
						}
					}
					if( methodInfo == nullptr && methodCandidates.empty() == false ) {
						methodInfo = methodCandidates[0];
					}
				}
				if( methodInfo == nullptr || methodInfo->type == nullptr || methodInfo->type->kind != semantic::Type::Kind::Function ) {
					MIRVariableIdentifier invalidVariable = this->currentFunction->allocateVariable(
						"_mref.invalid", hirExpression->resolvedType, false
					);
					return invalidVariable;
				}
				semantic::FunctionTypeSharedPointer functionType = std::static_pointer_cast<semantic::FunctionType>( methodInfo->type );
				std::string lambdaName = fmt::format( "_UR_mref_{}", this->lambdaCounter++ );
				MIRVariableIdentifier receiverVariable = INVALID_VARIABLE_IDENTIFIER;
				if( methodReference.isStaticReference == false && methodReference.receiverExpression != nullptr ) {
					receiverVariable = this->lowerExpression( methodReference.receiverExpression );
				}
				bool hasCapture = ( methodReference.isStaticReference == false );
				std::shared_ptr<MIRFunctionDefinition> savedFunction = this->currentFunction;
				std::shared_ptr<MIRBasicBlock> savedBlock = this->currentBlock;
				std::unordered_map<std::string, MIRVariableIdentifier> savedVariableNameMap = this->variableNameMap;
				std::string savedClassName = this->currentClassName;
				std::string savedParentClassName = this->currentParentClassName;
				MIRInstructionIdentifier savedNextInstruction = this->nextInstructionIdentifier;
				std::shared_ptr<MIRFunctionDefinition> thunkFunction = std::make_shared<MIRFunctionDefinition>();
				thunkFunction->functionName = lambdaName;
				thunkFunction->returnTypeDescriptor = functionType->returnType;
				thunkFunction->sourceLocation = methodReference.sourceLocation;
				this->currentFunction = thunkFunction;
				this->nextInstructionIdentifier = 0;
				this->variableNameMap.clear();
				this->currentClassName = "";
				this->currentParentClassName = "";
				std::shared_ptr<MIRBasicBlock> thunkEntry = thunkFunction->createBasicBlock( "entry" );
				this->switchToBlock( thunkEntry );
				thunkFunction->entryBlockIdentifier = thunkEntry->blockIdentifier;
				std::vector<MIRVariableIdentifier> explicitParamVars;
				for( size_t parameterIndex = 0; parameterIndex < functionType->parameterTypes.size(); parameterIndex++ ) {
					std::string parameterName = fmt::format( "__arg{}", parameterIndex );
					MIRVariableIdentifier parameterVariable = thunkFunction->allocateVariable(
						parameterName, functionType->parameterTypes[parameterIndex], false
					);
					thunkFunction->variableDescriptorTable[parameterVariable].isParameterVariable = true;
					thunkFunction->parameterVariableIdentifiers.push_back( parameterVariable );
					explicitParamVars.push_back( parameterVariable );
				}
				semantic::TypeSharedPointer environmentPointerType = std::make_shared<semantic::Type>( semantic::Type::Kind::Pointer, "ptr" );
				MIRVariableIdentifier environmentParam = thunkFunction->allocateVariable( "__env", environmentPointerType, false );
				thunkFunction->variableDescriptorTable[environmentParam].isParameterVariable = true;
				thunkFunction->parameterVariableIdentifiers.push_back( environmentParam );
				MIRInstruction callInstruction( MIRInstructionKind::CallFunction );
				callInstruction.calledFunctionQualifiedName = fmt::format( "{}.{}", methodReference.ownerQualifiedName, methodReference.methodName );
				if( hasCapture ) {
					semantic::TypeSharedPointer receiverType = ( methodReference.receiverExpression != nullptr ) ? methodReference.receiverExpression->resolvedType : ownerType;
					semantic::TypeSharedPointer slotIndexType = std::make_shared<semantic::IntegerType>( 64, true );
					MIRVariableIdentifier slotIndexVariable = thunkFunction->allocateVariable( "cap.index.recv", slotIndexType, false );
					MIRInstruction slotIndexInstruction( MIRInstructionKind::ConstantInteger );
					slotIndexInstruction.integerConstantValue = 0;
					slotIndexInstruction.operandType = slotIndexType;
					slotIndexInstruction.destinationVariable = slotIndexVariable;
					this->emitInstruction( slotIndexInstruction );
					MIRVariableIdentifier slotAddressVariable = thunkFunction->allocateVariable( "cap.slot.recv", environmentPointerType, false );
					MIRInstruction slotAddressInstruction( MIRInstructionKind::ComputeIndexAddress );
					slotAddressInstruction.sourceOperands.push_back( environmentParam );
					slotAddressInstruction.sourceOperands.push_back( slotIndexVariable );
					slotAddressInstruction.operandType = slotIndexType;
					slotAddressInstruction.destinationVariable = slotAddressVariable;
					this->emitInstruction( slotAddressInstruction );
					MIRVariableIdentifier loadedSlotVariable = thunkFunction->allocateVariable( "__env.unpack.recv.slot", slotIndexType, false );
					MIRInstruction loadedSlotInstruction( MIRInstructionKind::DereferencePointer );
					loadedSlotInstruction.sourceOperands.push_back( slotAddressVariable );
					loadedSlotInstruction.operandType = slotIndexType;
					loadedSlotInstruction.destinationVariable = loadedSlotVariable;
					this->emitInstruction( loadedSlotInstruction );
					MIRVariableIdentifier receiverOperand = loadedSlotVariable;
					if( receiverType != nullptr ) {
						MIRVariableIdentifier unpackedReceiver = thunkFunction->allocateVariable( "__env.unpack.recv", receiverType, false );
						MIRInstruction unpackInstruction( MIRInstructionKind::CastType );
						unpackInstruction.sourceOperands.push_back( loadedSlotVariable );
						unpackInstruction.castTargetType = receiverType;
						unpackInstruction.operandType = receiverType;
						unpackInstruction.destinationVariable = unpackedReceiver;
						this->emitInstruction( unpackInstruction );
						receiverOperand = unpackedReceiver;
					}
					callInstruction.sourceOperands.push_back( receiverOperand );
				}
				for( MIRVariableIdentifier paramVar : explicitParamVars ) {
					callInstruction.sourceOperands.push_back( paramVar );
				}
				callInstruction.operandType = functionType->returnType;
				if( functionType->returnType != nullptr && functionType->returnType->kind != semantic::Type::Kind::Void ) {
					MIRVariableIdentifier resultVariable = thunkFunction->allocateVariable( "_mref.result", functionType->returnType, false );
					callInstruction.destinationVariable = resultVariable;
					this->emitInstruction( callInstruction );
					MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
					returnInstruction.sourceOperands.push_back( resultVariable );
					this->emitTerminator( returnInstruction );
				}
				else {
					this->emitInstruction( callInstruction );
					MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
					this->emitTerminator( returnInstruction );
				}
								this->currentModule->functionDefinitions.push_back( thunkFunction );

				this->currentFunction = savedFunction;
				this->currentBlock = savedBlock;
				this->variableNameMap = savedVariableNameMap;
				this->currentClassName = savedClassName;
				this->currentParentClassName = savedParentClassName;
				this->nextInstructionIdentifier = savedNextInstruction;

				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
					"_mref_ptr", hirExpression->resolvedType, false
				);
				MIRInstruction makeClosureInstruction( MIRInstructionKind::MakeClosure );
				makeClosureInstruction.destinationVariable = resultVariable;
				makeClosureInstruction.calledFunctionQualifiedName = lambdaName;
				makeClosureInstruction.operandType = hirExpression->resolvedType;
				if( hasCapture && receiverVariable != INVALID_VARIABLE_IDENTIFIER ) {
					makeClosureInstruction.sourceOperands.push_back( receiverVariable );
				}
				return this->emitInstruction( makeClosureInstruction );
			}
			case hir::HIRNodeKind::Yield: {
				hir::HIRYield& yieldNode = static_cast<hir::HIRYield&>( *hirExpression );
				MIRInstruction yieldInstruction( MIRInstructionKind::Yield );
				if( yieldNode.yieldedExpression != nullptr ) {
					MIRVariableIdentifier yieldedValue = this->lowerExpression( yieldNode.yieldedExpression );
					yieldInstruction.sourceOperands.push_back( yieldedValue );
				}
				yieldInstruction.sourceLocation = yieldNode.sourceLocation;
				this->emitInstruction( yieldInstruction );
				return INVALID_VARIABLE_IDENTIFIER;
			}
			case hir::HIRNodeKind::Await: {
				hir::HIRAwait& awaitNode = static_cast<hir::HIRAwait&>( *hirExpression );
				MIRVariableIdentifier awaitedValue = this->lowerExpression( awaitNode.awaitedExpression );
				MIRInstruction awaitCall( MIRInstructionKind::CallFunction );
				awaitCall.calledFunctionQualifiedName = "__runtime_await";
				awaitCall.sourceOperands.push_back( awaitedValue );
				semantic::TypeSharedPointer resultType = awaitNode.resolvedType;
				if( resultType == nullptr ) {
					resultType = std::make_shared<semantic::IntegerType>( 64, true ); resultType->name = semantic::qualname::classes::i64::Name; resultType->qualified = semantic::qualname::classes::i64::Qualified;
				}
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
					"await.result", resultType, false
				);
				awaitCall.destinationVariable = resultVariable;
				awaitCall.operandType = resultType;
				awaitCall.sourceLocation = awaitNode.sourceLocation;
				if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
					awaitCall.landingPadTarget = this->activeLandingPad;
				}
				this->emitInstruction( awaitCall );
				return resultVariable;
			}
			case hir::HIRNodeKind::ArrayLiteral: {
				hir::HIRArrayLiteral& arrayLiteral = static_cast<hir::HIRArrayLiteral&>( *hirExpression );
				std::vector<MIRVariableIdentifier> elementVariables;
				for( const hir::HIRNodeSharedPointer& elementExpression : arrayLiteral.elementExpressions ) {
					elementVariables.push_back( this->lowerExpression( elementExpression ) );
				}
				int64_t elementCount = static_cast<int64_t>( elementVariables.size() );
				semantic::TypeSharedPointer listType = arrayLiteral.resolvedType;
				if( listType == nullptr ) {
					listType = std::make_shared<semantic::Type>( semantic::Type::Kind::Class, semantic::qualname::classes::arraylist::Name );
				}
				std::string listClassName = listType->qualified.empty() == false
					? listType->qualified : listType->name;
				size_t genericBracketPosition = listClassName.find( '<' );
				if( genericBracketPosition != std::string::npos ) {
					listClassName = listClassName.substr( 0, genericBracketPosition );
				}
				MIRInstruction capacityConstant( MIRInstructionKind::ConstantInteger );
				capacityConstant.integerConstantValue = elementCount < 16 ? 16 : elementCount;
				capacityConstant.operandType = std::make_shared<semantic::IntegerType>( 64, true ); capacityConstant.operandType->name = semantic::qualname::classes::i64::Name; capacityConstant.operandType->qualified = semantic::qualname::classes::i64::Qualified;
				capacityConstant.sourceLocation = arrayLiteral.sourceLocation;
				MIRVariableIdentifier capacityVariable = this->currentFunction->allocateVariable(
					"_arr_cap", capacityConstant.operandType, false
				);
				capacityConstant.destinationVariable = capacityVariable;
				this->emitInstruction( capacityConstant );
				MIRInstruction constructInstruction( MIRInstructionKind::ConstructObject );
				constructInstruction.sourceOperands.push_back( capacityVariable );
				constructInstruction.operandType = listType;
				constructInstruction.sourceLocation = arrayLiteral.sourceLocation;
				constructInstruction.calledFunctionQualifiedName = listClassName;
				MIRVariableIdentifier listVariable = this->currentFunction->allocateVariable(
					"_arr_literal", listType, false
				);
				constructInstruction.destinationVariable = listVariable;
				this->emitInstruction( constructInstruction );
				for( int64_t elementIndex = 0; elementIndex < elementCount; ++elementIndex ) {
					MIRInstruction addCall( MIRInstructionKind::CallFunction );
					addCall.calledFunctionQualifiedName = listClassName + ".add";
					addCall.sourceOperands.push_back( listVariable );
					addCall.sourceOperands.push_back( elementVariables[elementIndex] );
					addCall.operandType = std::make_shared<semantic::Type>( semantic::Type::Kind::Void, semantic::qualname::classes::Void::Name );
					addCall.sourceLocation = arrayLiteral.sourceLocation;
					MIRVariableIdentifier addResult = this->currentFunction->allocateVariable(
						"_arr_add", addCall.operandType, false
					);
					addCall.destinationVariable = addResult;
					if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
						addCall.landingPadTarget = this->activeLandingPad;
					}
					this->emitInstruction( addCall );
				}
				return listVariable;
			}
			case hir::HIRNodeKind::TupleLiteral: {
				hir::HIRTupleLiteral& tupleLiteral = static_cast<hir::HIRTupleLiteral&>( *hirExpression );
				std::vector<MIRVariableIdentifier> elementVariables;
				for( const hir::HIRNodeSharedPointer& elementExpression : tupleLiteral.elementExpressions ) {
					elementVariables.push_back( this->lowerExpression( elementExpression ) );
				}
				int64_t elementCount = static_cast<int64_t>( elementVariables.size() );
				semantic::TypeSharedPointer tupleClassType = tupleLiteral.resolvedType;
				if( tupleClassType == nullptr ) {
					tupleClassType = std::make_shared<semantic::Type>( semantic::Type::Kind::Class, semantic::qualname::classes::tuple::Name );
				}
				MIRInstruction countConstant( MIRInstructionKind::ConstantInteger );
				countConstant.integerConstantValue = elementCount;
				countConstant.operandType = std::make_shared<semantic::IntegerType>( 64, true ); countConstant.operandType->name = semantic::qualname::classes::i64::Name; countConstant.operandType->qualified = semantic::qualname::classes::i64::Qualified;
				countConstant.sourceLocation = tupleLiteral.sourceLocation;
				MIRVariableIdentifier countVariable = this->currentFunction->allocateVariable(
					"_tuple_count", countConstant.operandType, false
				);
				countConstant.destinationVariable = countVariable;
				this->emitInstruction( countConstant );
				MIRInstruction constructInstruction( MIRInstructionKind::ConstructObject );
				constructInstruction.sourceOperands.push_back( countVariable );
				constructInstruction.operandType = tupleClassType;
				constructInstruction.sourceLocation = tupleLiteral.sourceLocation;
				std::string constructedName = tupleClassType->qualified.empty() == false
					? tupleClassType->qualified : tupleClassType->name;
				size_t genericBracketPosition = constructedName.find( '<' );
				if( genericBracketPosition != std::string::npos ) {
					constructedName = constructedName.substr( 0, genericBracketPosition );
				}
				constructInstruction.calledFunctionQualifiedName = constructedName;
				MIRVariableIdentifier tupleVariable = this->currentFunction->allocateVariable(
					"_tuple_literal", tupleClassType, false
				);
				constructInstruction.destinationVariable = tupleVariable;
				this->emitInstruction( constructInstruction );
				for( int64_t elementIndex = 0; elementIndex < elementCount; ++elementIndex ) {
					MIRInstruction idxConstant( MIRInstructionKind::ConstantInteger );
					idxConstant.integerConstantValue = elementIndex;
					idxConstant.operandType = std::make_shared<semantic::IntegerType>( 64, true ); idxConstant.operandType->name = semantic::qualname::classes::i64::Name; idxConstant.operandType->qualified = semantic::qualname::classes::i64::Qualified;
					idxConstant.sourceLocation = tupleLiteral.sourceLocation;
					MIRVariableIdentifier idxVariable = this->currentFunction->allocateVariable(
						"_tuple_idx", idxConstant.operandType, false
					);
					idxConstant.destinationVariable = idxVariable;
					this->emitInstruction( idxConstant );
					MIRInstruction setCall( MIRInstructionKind::CallFunction );
					setCall.calledFunctionQualifiedName = constructedName + ".set";
					setCall.sourceOperands.push_back( tupleVariable );
					setCall.sourceOperands.push_back( idxVariable );
					setCall.sourceOperands.push_back( elementVariables[elementIndex] );
					setCall.operandType = std::make_shared<semantic::Type>( semantic::Type::Kind::Void, semantic::qualname::classes::Void::Name );
					setCall.sourceLocation = tupleLiteral.sourceLocation;
					MIRVariableIdentifier setResult = this->currentFunction->allocateVariable(
						"_tuple_set", setCall.operandType, false
					);
					setCall.destinationVariable = setResult;
					if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
						setCall.landingPadTarget = this->activeLandingPad;
					}
					this->emitInstruction( setCall );
				}
				return tupleVariable;
			}
			case hir::HIRNodeKind::Comprehension: {
				hir::HIRComprehension& comprehension = static_cast<hir::HIRComprehension&>( *hirExpression );
				semantic::TypeSharedPointer listType = comprehension.resolvedType;
				if( listType == nullptr ) {
					listType = std::make_shared<semantic::Type>( semantic::Type::Kind::Class, semantic::qualname::classes::arraylist::Name );
				}
				std::string listClassName = listType->qualified.empty() == false
					? listType->qualified : listType->name;
				size_t genericBracketPosition = listClassName.find( '<' );
				if( genericBracketPosition != std::string::npos ) {
					listClassName = listClassName.substr( 0, genericBracketPosition );
				}
				MIRInstruction constructInstruction( MIRInstructionKind::ConstructObject );
				constructInstruction.operandType = listType;
				constructInstruction.sourceLocation = comprehension.sourceLocation;
				constructInstruction.calledFunctionQualifiedName = listClassName;
				MIRVariableIdentifier listVariable = this->currentFunction->allocateVariable(
					"_comp_list", listType, false
				);
				constructInstruction.destinationVariable = listVariable;
				this->emitInstruction( constructInstruction );
				bool isRangeIterable = comprehension.iterableExpression != nullptr &&
					comprehension.iterableExpression->nodeKind == hir::HIRNodeKind::RangeExpression;
				if( isRangeIterable ) {
					hir::HIRRangeExpression& rangeExpression = static_cast<hir::HIRRangeExpression&>( *comprehension.iterableExpression );
					MIRVariableIdentifier startVariable = this->lowerExpression( rangeExpression.rangeStart );
					MIRVariableIdentifier endVariable = this->lowerExpression( rangeExpression.rangeEnd );
					semantic::TypeSharedPointer integerType = std::make_shared<semantic::IntegerType>( 64, true ); integerType->name = semantic::qualname::classes::i64::Name; integerType->qualified = semantic::qualname::classes::i64::Qualified;
					MIRInstruction loopVarInit( MIRInstructionKind::AllocateLocal );
					loopVarInit.operandType = comprehension.iteratorVariableType != nullptr
						? comprehension.iteratorVariableType : integerType;
					loopVarInit.sourceLocation = comprehension.sourceLocation;
					MIRVariableIdentifier loopVariable = this->currentFunction->allocateVariable(
						comprehension.iteratorVariableName, loopVarInit.operandType, true
					);
					loopVarInit.destinationVariable = loopVariable;
					this->emitInstruction( loopVarInit );
					this->variableNameMap[comprehension.iteratorVariableName] = loopVariable;
					MIRInstruction storeStart( MIRInstructionKind::StoreVariable );
					storeStart.destinationVariable = loopVariable;
					storeStart.sourceOperands.push_back( startVariable );
					storeStart.sourceLocation = comprehension.sourceLocation;
					this->emitInstruction( storeStart );
					std::shared_ptr<MIRBasicBlock> headerBlock = std::make_shared<MIRBasicBlock>(
						this->currentFunction->controlFlowBlocks.size()
					);
					headerBlock->blockLabel = "comp.header";
					this->currentFunction->controlFlowBlocks.push_back( headerBlock );
					std::shared_ptr<MIRBasicBlock> bodyBlock = std::make_shared<MIRBasicBlock>(
						this->currentFunction->controlFlowBlocks.size()
					);
					bodyBlock->blockLabel = "comp.body";
					this->currentFunction->controlFlowBlocks.push_back( bodyBlock );
					std::shared_ptr<MIRBasicBlock> updateBlock = std::make_shared<MIRBasicBlock>(
						this->currentFunction->controlFlowBlocks.size()
					);
					updateBlock->blockLabel = "comp.update";
					this->currentFunction->controlFlowBlocks.push_back( updateBlock );
					std::shared_ptr<MIRBasicBlock> exitBlock = std::make_shared<MIRBasicBlock>(
						this->currentFunction->controlFlowBlocks.size()
					);
					exitBlock->blockLabel = "comp.exit";
					this->currentFunction->controlFlowBlocks.push_back( exitBlock );
					MIRInstruction jumpToHeader( MIRInstructionKind::JumpUnconditional );
					jumpToHeader.trueBranchTarget = headerBlock->blockIdentifier;
					this->emitTerminator( jumpToHeader );
					this->switchToBlock( headerBlock );
					MIRInstruction loadLoopVar( MIRInstructionKind::LoadVariable );
					loadLoopVar.sourceOperands.push_back( loopVariable );
					loadLoopVar.operandType = integerType;
					loadLoopVar.sourceLocation = comprehension.sourceLocation;
					MIRVariableIdentifier currentLoopValue = this->currentFunction->allocateVariable(
						"_comp_cur", integerType, false
					);
					loadLoopVar.destinationVariable = currentLoopValue;
					this->emitInstruction( loadLoopVar );
					MIRInstructionKind compareKind = rangeExpression.isInclusive
						? MIRInstructionKind::CompareLessEqual : MIRInstructionKind::CompareLessThan;
					MIRInstruction compareInstruction( compareKind );
					compareInstruction.sourceOperands.push_back( currentLoopValue );
					compareInstruction.sourceOperands.push_back( endVariable );
					compareInstruction.operandType = std::make_shared<semantic::Type>( semantic::Type::Kind::Bool, semantic::qualname::classes::boolean::Name );
					compareInstruction.sourceLocation = comprehension.sourceLocation;
					MIRVariableIdentifier compareResult = this->currentFunction->allocateVariable(
						"_comp_cond", compareInstruction.operandType, false
					);
					compareInstruction.destinationVariable = compareResult;
					this->emitInstruction( compareInstruction );
					MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
					branchInstruction.sourceOperands.push_back( compareResult );
					branchInstruction.trueBranchTarget = bodyBlock->blockIdentifier;
					branchInstruction.falseBranchTarget = exitBlock->blockIdentifier;
					this->emitTerminator( branchInstruction );
					this->switchToBlock( bodyBlock );
					MIRVariableIdentifier keyResult = INVALID_VARIABLE_IDENTIFIER;
					if( comprehension.keyExpression != nullptr ) {
						keyResult = this->lowerExpression( comprehension.keyExpression );
					}
					MIRVariableIdentifier bodyResult = this->lowerExpression( comprehension.bodyExpression );
					if( comprehension.conditionExpression != nullptr ) {
						MIRVariableIdentifier condResult = this->lowerExpression( comprehension.conditionExpression );
						std::shared_ptr<MIRBasicBlock> addBlock = std::make_shared<MIRBasicBlock>(
							this->currentFunction->controlFlowBlocks.size()
						);
						addBlock->blockLabel = "comp.add";
						this->currentFunction->controlFlowBlocks.push_back( addBlock );
						MIRInstruction condBranch( MIRInstructionKind::BranchConditional );
						condBranch.sourceOperands.push_back( condResult );
						condBranch.trueBranchTarget = addBlock->blockIdentifier;
						condBranch.falseBranchTarget = updateBlock->blockIdentifier;
						this->emitTerminator( condBranch );
						this->switchToBlock( addBlock );
					}
					MIRInstruction insertCall( MIRInstructionKind::CallFunction );
					if( comprehension.comprehensionKind == hir::HIRComprehension::ComprehensionKind::Map ) {
						insertCall.calledFunctionQualifiedName = listClassName + ".put";
						insertCall.sourceOperands.push_back( listVariable );
						insertCall.sourceOperands.push_back( keyResult );
						insertCall.sourceOperands.push_back( bodyResult );
					}
					else {
						insertCall.calledFunctionQualifiedName = listClassName + ".add";
						insertCall.sourceOperands.push_back( listVariable );
						insertCall.sourceOperands.push_back( bodyResult );
					}
					insertCall.operandType = std::make_shared<semantic::Type>( semantic::Type::Kind::Void, semantic::qualname::classes::Void::Name );
					insertCall.sourceLocation = comprehension.sourceLocation;
					MIRVariableIdentifier insertResult = this->currentFunction->allocateVariable(
						"_comp_insert", insertCall.operandType, false
					);
					insertCall.destinationVariable = insertResult;
					if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
						insertCall.landingPadTarget = this->activeLandingPad;
					}
					this->emitInstruction( insertCall );
					MIRInstruction jumpToUpdate( MIRInstructionKind::JumpUnconditional );
					jumpToUpdate.trueBranchTarget = updateBlock->blockIdentifier;
					this->emitTerminator( jumpToUpdate );
					this->switchToBlock( updateBlock );
					MIRInstruction loadLoopVarUpdate( MIRInstructionKind::LoadVariable );
					loadLoopVarUpdate.sourceOperands.push_back( loopVariable );
					loadLoopVarUpdate.operandType = integerType;
					loadLoopVarUpdate.sourceLocation = comprehension.sourceLocation;
					MIRVariableIdentifier currentLoopValueUpdate = this->currentFunction->allocateVariable(
						"_comp_cur_upd", integerType, false
					);
					loadLoopVarUpdate.destinationVariable = currentLoopValueUpdate;
					this->emitInstruction( loadLoopVarUpdate );
					MIRInstruction oneConstant( MIRInstructionKind::ConstantInteger );
					oneConstant.integerConstantValue = 1;
					oneConstant.operandType = integerType;
					oneConstant.sourceLocation = comprehension.sourceLocation;
					MIRVariableIdentifier oneVariable = this->currentFunction->allocateVariable(
						"_comp_one", integerType, false
					);
					oneConstant.destinationVariable = oneVariable;
					this->emitInstruction( oneConstant );
					MIRInstruction incrementLoop( MIRInstructionKind::AddInteger );
					incrementLoop.sourceOperands.push_back( currentLoopValueUpdate );
					incrementLoop.sourceOperands.push_back( oneVariable );
					incrementLoop.operandType = integerType;
					incrementLoop.sourceLocation = comprehension.sourceLocation;
					MIRVariableIdentifier incrementedLoop = this->currentFunction->allocateVariable(
						"_comp_next", integerType, false
					);
					incrementLoop.destinationVariable = incrementedLoop;
					this->emitInstruction( incrementLoop );
					MIRInstruction storeLoopVar( MIRInstructionKind::StoreVariable );
					storeLoopVar.destinationVariable = loopVariable;
					storeLoopVar.sourceOperands.push_back( incrementedLoop );
					storeLoopVar.sourceLocation = comprehension.sourceLocation;
					this->emitInstruction( storeLoopVar );
					MIRInstruction jumpBackToHeader( MIRInstructionKind::JumpUnconditional );
					jumpBackToHeader.trueBranchTarget = headerBlock->blockIdentifier;
					this->emitTerminator( jumpBackToHeader );
					this->switchToBlock( exitBlock );
					return listVariable;
				}
				MIRVariableIdentifier iterableVariable = this->lowerExpression( comprehension.iterableExpression );
				if( iterableVariable == INVALID_VARIABLE_IDENTIFIER ) {
					return INVALID_VARIABLE_IDENTIFIER;
				}
				semantic::TypeSharedPointer iterableResolvedType = comprehension.iterableExpression->resolvedType;
				if( iterableResolvedType == nullptr ||
					( iterableResolvedType->kind != semantic::Type::Kind::Class &&
					  iterableResolvedType->kind != semantic::Type::Kind::Interface ) ) {
					return INVALID_VARIABLE_IDENTIFIER;
				}
				std::string iteratorClassName = iterableResolvedType->qualified.empty() == false
					? iterableResolvedType->qualified : iterableResolvedType->name;
				size_t iterableGenericBracket = iteratorClassName.find( '<' );
				if( iterableGenericBracket != std::string::npos ) {
					iteratorClassName = iteratorClassName.substr( 0, iterableGenericBracket );
				}
				MIRVariableIdentifier iteratorVariable = iterableVariable;
				std::string iteratorMethodClassName = iteratorClassName;
				semantic::TypeSharedPointer iteratorSemaType = iterableResolvedType;
				if( iterableResolvedType->kind == semantic::Type::Kind::Interface ) {
					semantic::InterfaceTypeSharedPointer iterableInterfaceType = std::static_pointer_cast<semantic::InterfaceType>( iterableResolvedType );
					semantic::MethodInfo* iteratorMethodInfo = iterableInterfaceType->findMethod( semantic::qualname::interfaces::iterable::methods::Iterator );
					if( iteratorMethodInfo != nullptr ) {
						semantic::TypeSharedPointer iteratorReturnType = nullptr;
						if( iteratorMethodInfo->type != nullptr && iteratorMethodInfo->type->kind == semantic::Type::Kind::Function ) {
							iteratorReturnType = std::static_pointer_cast<semantic::FunctionType>( iteratorMethodInfo->type )->returnType;
						}
						MIRVariableIdentifier iteratorResult = this->currentFunction->allocateVariable( "_comp_iter_obj", iteratorReturnType, true );
						MIRInstruction allocIterator( MIRInstructionKind::AllocateLocal );
						allocIterator.destinationVariable = iteratorResult;
						allocIterator.operandType = iteratorReturnType;
						this->emitInstruction( allocIterator );
						MIRInstruction iteratorCall( MIRInstructionKind::CallFunction );
						iteratorCall.calledFunctionQualifiedName = iteratorClassName + ".iterator";
						iteratorCall.sourceOperands.push_back( iterableVariable );
						iteratorCall.operandType = iteratorReturnType;
						iteratorCall.sourceLocation = comprehension.sourceLocation;
						MIRVariableIdentifier iteratorCallResult = this->currentFunction->allocateVariable( "_comp_iter_call", iteratorReturnType, false );
						iteratorCall.destinationVariable = iteratorCallResult;
						this->emitInstruction( iteratorCall );
						MIRInstruction storeIterator( MIRInstructionKind::StoreVariable );
						storeIterator.destinationVariable = iteratorResult;
						storeIterator.sourceOperands.push_back( iteratorCallResult );
						this->emitInstruction( storeIterator );
						iteratorVariable = iteratorResult;
						if( iteratorReturnType != nullptr ) {
							iteratorSemaType = iteratorReturnType;
							std::string iterRetName = iteratorReturnType->name;
							size_t iterRetGenBracket = iterRetName.find( '<' );
							if( iterRetGenBracket != std::string::npos ) {
								iterRetName = iterRetName.substr( 0, iterRetGenBracket );
							}
							iteratorMethodClassName = iterRetName;
						}
					}
					else {
						semantic::MethodInfo* hasMethodInfo = iterableInterfaceType->findMethod( semantic::qualname::interfaces::iterator::methods::Has );
						semantic::MethodInfo* nextMethodInfo = iterableInterfaceType->findMethod( semantic::qualname::interfaces::iterator::methods::Next );
						if( hasMethodInfo == nullptr || nextMethodInfo == nullptr ) {
							return INVALID_VARIABLE_IDENTIFIER;
						}
					}
				}
				else {
					semantic::ClassTypeSharedPointer iterableClassType = std::static_pointer_cast<semantic::ClassType>( iterableResolvedType );
					if( iterableClassType->implementsInterface( semantic::qualname::Iterator ) == false &&
						iterableClassType->implementsInterface( semantic::qualname::Iterable ) == false ) {
						return INVALID_VARIABLE_IDENTIFIER;
					}
					if( iterableClassType->implementsInterface( semantic::qualname::Iterable ) ) {
						semantic::MethodInfo* iteratorMethodInfo = iterableClassType->findMethod( semantic::qualname::interfaces::iterable::methods::Iterator );
						if( iteratorMethodInfo == nullptr ) {
							return INVALID_VARIABLE_IDENTIFIER;
						}
						semantic::TypeSharedPointer iteratorReturnType = nullptr;
						if( iteratorMethodInfo->type != nullptr && iteratorMethodInfo->type->kind == semantic::Type::Kind::Function ) {
							iteratorReturnType = std::static_pointer_cast<semantic::FunctionType>( iteratorMethodInfo->type )->returnType;
						}
						MIRVariableIdentifier iteratorResult = this->currentFunction->allocateVariable( "_comp_iter_obj", iteratorReturnType, true );
						MIRInstruction allocIterator( MIRInstructionKind::AllocateLocal );
						allocIterator.destinationVariable = iteratorResult;
						allocIterator.operandType = iteratorReturnType;
						this->emitInstruction( allocIterator );
						MIRInstruction iteratorCall( MIRInstructionKind::CallFunction );
						iteratorCall.calledFunctionQualifiedName = iteratorClassName + ".iterator";
						iteratorCall.sourceOperands.push_back( iterableVariable );
						iteratorCall.operandType = iteratorReturnType;
						iteratorCall.sourceLocation = comprehension.sourceLocation;
						MIRVariableIdentifier iteratorCallResult = this->currentFunction->allocateVariable( "_comp_iter_call", iteratorReturnType, false );
						iteratorCall.destinationVariable = iteratorCallResult;
						this->emitInstruction( iteratorCall );
						MIRInstruction storeIterator( MIRInstructionKind::StoreVariable );
						storeIterator.destinationVariable = iteratorResult;
						storeIterator.sourceOperands.push_back( iteratorCallResult );
						this->emitInstruction( storeIterator );
						iteratorVariable = iteratorResult;
						if( iteratorReturnType != nullptr ) {
							iteratorSemaType = iteratorReturnType;
							std::string iterRetName = iteratorReturnType->name;
							size_t iterRetGenBracket = iterRetName.find( '<' );
							if( iterRetGenBracket != std::string::npos ) {
								iterRetName = iterRetName.substr( 0, iterRetGenBracket );
							}
							iteratorMethodClassName = iterRetName;
						}
					}
				}
				semantic::TypeSharedPointer nextReturnType = comprehension.iteratorVariableType;
				if( nextReturnType == nullptr && iteratorSemaType != nullptr ) {
					semantic::MethodInfo* nextMethodInfo = nullptr;
					if( iteratorSemaType->kind == semantic::Type::Kind::Class ) {
						nextMethodInfo = std::static_pointer_cast<semantic::ClassType>( iteratorSemaType )->findMethod( semantic::qualname::interfaces::iterator::methods::Next );
					}
					else if( iteratorSemaType->kind == semantic::Type::Kind::Interface ) {
						nextMethodInfo = std::static_pointer_cast<semantic::InterfaceType>( iteratorSemaType )->findMethod( semantic::qualname::interfaces::iterator::methods::Next );
					}
					if( nextMethodInfo != nullptr && nextMethodInfo->type != nullptr && nextMethodInfo->type->kind == semantic::Type::Kind::Function ) {
						nextReturnType = std::static_pointer_cast<semantic::FunctionType>( nextMethodInfo->type )->returnType;
					}
				}
				semantic::TypeSharedPointer loopValueType = comprehension.iteratorVariableType != nullptr
					? comprehension.iteratorVariableType : nextReturnType;
				MIRVariableIdentifier loopValueVariable = this->currentFunction->allocateVariable(
					comprehension.iteratorVariableName, loopValueType, true
				);
				this->variableNameMap[comprehension.iteratorVariableName] = loopValueVariable;
				MIRInstruction allocateLoopValue( MIRInstructionKind::AllocateLocal );
				allocateLoopValue.destinationVariable = loopValueVariable;
				allocateLoopValue.operandType = loopValueType;
				allocateLoopValue.sourceLocation = comprehension.sourceLocation;
				this->emitInstruction( allocateLoopValue );
				std::shared_ptr<MIRBasicBlock> iterationHeaderBlock = this->currentFunction->createBasicBlock( "comp.iter.header" );
				std::shared_ptr<MIRBasicBlock> iterationBodyBlock = this->currentFunction->createBasicBlock( "comp.iter.body" );
				std::shared_ptr<MIRBasicBlock> iterationUpdateBlock = this->currentFunction->createBasicBlock( "comp.update" );
				std::shared_ptr<MIRBasicBlock> iterationExitBlock = this->currentFunction->createBasicBlock( "comp.exit" );
				MIRInstruction jumpToIterationHeader( MIRInstructionKind::JumpUnconditional );
				jumpToIterationHeader.trueBranchTarget = iterationHeaderBlock->blockIdentifier;
				this->emitTerminator( jumpToIterationHeader );
				this->switchToBlock( iterationHeaderBlock );
				semantic::TypeSharedPointer booleanType = std::make_shared<semantic::Type>( semantic::Type::Kind::Bool, semantic::qualname::classes::boolean::Name );
				MIRInstruction hasCall( MIRInstructionKind::CallFunction );
				hasCall.calledFunctionQualifiedName = iteratorMethodClassName + ".has";
				hasCall.sourceOperands.push_back( iteratorVariable );
				hasCall.operandType = booleanType;
				hasCall.sourceLocation = comprehension.sourceLocation;
				MIRVariableIdentifier hasResult = this->currentFunction->allocateVariable( "_comp_iter_has", booleanType, false );
				hasCall.destinationVariable = hasResult;
				if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
					hasCall.landingPadTarget = this->activeLandingPad;
				}
				this->emitInstruction( hasCall );
				MIRInstruction hasBranch( MIRInstructionKind::BranchConditional );
				hasBranch.sourceOperands.push_back( hasResult );
				hasBranch.trueBranchTarget = iterationBodyBlock->blockIdentifier;
				hasBranch.falseBranchTarget = iterationExitBlock->blockIdentifier;
				this->emitTerminator( hasBranch );
				this->switchToBlock( iterationBodyBlock );
				MIRInstruction nextCall( MIRInstructionKind::CallFunction );
				nextCall.calledFunctionQualifiedName = iteratorMethodClassName + ".next";
				nextCall.sourceOperands.push_back( iteratorVariable );
				nextCall.operandType = nextReturnType;
				nextCall.sourceLocation = comprehension.sourceLocation;
				MIRVariableIdentifier nextResult = this->currentFunction->allocateVariable( "_comp_iter_next", nextReturnType, false );
				nextCall.destinationVariable = nextResult;
				if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
					nextCall.landingPadTarget = this->activeLandingPad;
				}
				this->emitInstruction( nextCall );
				MIRInstruction storeLoopValue( MIRInstructionKind::StoreVariable );
				storeLoopValue.destinationVariable = loopValueVariable;
				storeLoopValue.sourceOperands.push_back( nextResult );
				this->emitInstruction( storeLoopValue );
				MIRVariableIdentifier keyResult = INVALID_VARIABLE_IDENTIFIER;
				if( comprehension.keyExpression != nullptr ) {
					keyResult = this->lowerExpression( comprehension.keyExpression );
				}
				MIRVariableIdentifier bodyResult = this->lowerExpression( comprehension.bodyExpression );
				if( comprehension.conditionExpression != nullptr ) {
					MIRVariableIdentifier condResult = this->lowerExpression( comprehension.conditionExpression );
					std::shared_ptr<MIRBasicBlock> addBlock = this->currentFunction->createBasicBlock( "comp.add" );
					MIRInstruction condBranch( MIRInstructionKind::BranchConditional );
					condBranch.sourceOperands.push_back( condResult );
					condBranch.trueBranchTarget = addBlock->blockIdentifier;
					condBranch.falseBranchTarget = iterationUpdateBlock->blockIdentifier;
					this->emitTerminator( condBranch );
					this->switchToBlock( addBlock );
				}
				MIRInstruction insertCall( MIRInstructionKind::CallFunction );
				if( comprehension.comprehensionKind == hir::HIRComprehension::ComprehensionKind::Map ) {
					insertCall.calledFunctionQualifiedName = listClassName + ".put";
					insertCall.sourceOperands.push_back( listVariable );
					insertCall.sourceOperands.push_back( keyResult );
					insertCall.sourceOperands.push_back( bodyResult );
				}
				else {
					insertCall.calledFunctionQualifiedName = listClassName + ".add";
					insertCall.sourceOperands.push_back( listVariable );
					insertCall.sourceOperands.push_back( bodyResult );
				}
				insertCall.operandType = std::make_shared<semantic::Type>( semantic::Type::Kind::Void, semantic::qualname::classes::Void::Name );
				insertCall.sourceLocation = comprehension.sourceLocation;
				MIRVariableIdentifier insertResult = this->currentFunction->allocateVariable(
					"_comp_insert", insertCall.operandType, false
				);
				insertCall.destinationVariable = insertResult;
				if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
					insertCall.landingPadTarget = this->activeLandingPad;
				}
				this->emitInstruction( insertCall );
				MIRInstruction jumpToUpdate( MIRInstructionKind::JumpUnconditional );
				jumpToUpdate.trueBranchTarget = iterationUpdateBlock->blockIdentifier;
				this->emitTerminator( jumpToUpdate );
				this->switchToBlock( iterationUpdateBlock );
				MIRInstruction jumpBackToIterationHeader( MIRInstructionKind::JumpUnconditional );
				jumpBackToIterationHeader.trueBranchTarget = iterationHeaderBlock->blockIdentifier;
				this->emitTerminator( jumpBackToIterationHeader );
				this->switchToBlock( iterationExitBlock );
				return listVariable;
			}
			case hir::HIRNodeKind::MapLiteral: {
				hir::HIRMapLiteral& mapLiteral = static_cast<hir::HIRMapLiteral&>( *hirExpression );
				semantic::TypeSharedPointer mapType = mapLiteral.resolvedType;
				if( mapType == nullptr ) {
					mapType = std::make_shared<semantic::Type>( semantic::Type::Kind::Class, semantic::qualname::classes::hashmap::Name );
				}
				std::string mapClassName = mapType->qualified.empty() == false
					? mapType->qualified : mapType->name;
				size_t genericBracketPosition = mapClassName.find( '<' );
				if( genericBracketPosition != std::string::npos ) {
					mapClassName = mapClassName.substr( 0, genericBracketPosition );
				}
				MIRInstruction constructInstruction( MIRInstructionKind::ConstructObject );
				constructInstruction.operandType = mapType;
				constructInstruction.sourceLocation = mapLiteral.sourceLocation;
				constructInstruction.calledFunctionQualifiedName = mapClassName;
				MIRVariableIdentifier mapVariable = this->currentFunction->allocateVariable(
					"_map_literal", mapType, false
				);
				constructInstruction.destinationVariable = mapVariable;
				this->emitInstruction( constructInstruction );
				for( const std::pair<hir::HIRNodeSharedPointer, hir::HIRNodeSharedPointer>& entry : mapLiteral.entries ) {
					MIRVariableIdentifier keyVariable = this->lowerExpression( entry.first );
					MIRVariableIdentifier valueVariable = this->lowerExpression( entry.second );
					MIRInstruction putCall( MIRInstructionKind::CallFunction );
					putCall.calledFunctionQualifiedName = mapClassName + ".put";
					putCall.sourceOperands.push_back( mapVariable );
					putCall.sourceOperands.push_back( keyVariable );
					putCall.sourceOperands.push_back( valueVariable );
					putCall.operandType = std::make_shared<semantic::Type>( semantic::Type::Kind::Void, semantic::qualname::classes::Void::Name );
					putCall.sourceLocation = mapLiteral.sourceLocation;
					MIRVariableIdentifier putResult = this->currentFunction->allocateVariable(
						"_map_put", putCall.operandType, false
					);
					putCall.destinationVariable = putResult;
					if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
						putCall.landingPadTarget = this->activeLandingPad;
					}
					this->emitInstruction( putCall );
				}
				return mapVariable;
			}
			case hir::HIRNodeKind::SetLiteral: {
				hir::HIRSetLiteral& setLiteral = static_cast<hir::HIRSetLiteral&>( *hirExpression );
				semantic::TypeSharedPointer setType = setLiteral.resolvedType;
				if( setType == nullptr ) {
					setType = std::make_shared<semantic::Type>( semantic::Type::Kind::Class, semantic::qualname::classes::hashset::Name );
				}
				std::string setClassName = setType->qualified.empty() == false
					? setType->qualified : setType->name;
				size_t genericBracketPosition = setClassName.find( '<' );
				if( genericBracketPosition != std::string::npos ) {
					setClassName = setClassName.substr( 0, genericBracketPosition );
				}
				MIRInstruction constructInstruction( MIRInstructionKind::ConstructObject );
				constructInstruction.operandType = setType;
				constructInstruction.sourceLocation = setLiteral.sourceLocation;
				constructInstruction.calledFunctionQualifiedName = setClassName;
				MIRVariableIdentifier setVariable = this->currentFunction->allocateVariable(
					"_set_literal", setType, false
				);
				constructInstruction.destinationVariable = setVariable;
				this->emitInstruction( constructInstruction );
				for( const hir::HIRNodeSharedPointer& elementExpression : setLiteral.elementExpressions ) {
					MIRVariableIdentifier elementVariable = this->lowerExpression( elementExpression );
					MIRInstruction addCall( MIRInstructionKind::CallFunction );
					addCall.calledFunctionQualifiedName = setClassName + ".add";
					addCall.sourceOperands.push_back( setVariable );
					addCall.sourceOperands.push_back( elementVariable );
					addCall.operandType = std::make_shared<semantic::Type>( semantic::Type::Kind::Void, semantic::qualname::classes::Void::Name );
					addCall.sourceLocation = setLiteral.sourceLocation;
					MIRVariableIdentifier addResult = this->currentFunction->allocateVariable(
						"_set_add", addCall.operandType, false
					);
					addCall.destinationVariable = addResult;
					if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
						addCall.landingPadTarget = this->activeLandingPad;
					}
					this->emitInstruction( addCall );
				}
				return setVariable;
			}
			default:
				return INVALID_VARIABLE_IDENTIFIER;
		}
	}
	
	int MIRLowering::typeSizeInBytes( const semantic::TypeSharedPointer& type ) {
		if( type == nullptr ) {
			return 1;
		}
		if( type->kind == semantic::Type::Kind::Pointer ||
			type->kind == semantic::Type::Kind::Reference ||
			type->kind == semantic::Type::Kind::Callable ||
			type->kind == semantic::Type::Kind::Function ) {
			return 8;
		}
		const std::string& sizeName = type->name;
		if( sizeName == "I8" || sizeName == "U8" || sizeName == "Byte" || sizeName == "Char" ||
			sizeName == "Boolean" ) {
			return 1;
		}
		if( sizeName == "I16" || sizeName == "U16" ) {
			return 2;
		}
		if( sizeName == "I32" || sizeName == "U32" || sizeName == "F32" || sizeName == "Float" ) {
			return 4;
		}
		if( sizeName == "I64" || sizeName == "U64" || sizeName == "F64" || sizeName == "Double" ||
			sizeName == "Int" || sizeName == "UInt" || sizeName == "Integer" || sizeName == "Long" ) {
			return 8;
		}
		std::string layoutName = type->qualified.empty() ? type->name : type->qualified;
		size_t genericPosition = layoutName.find( '<' );
		if( genericPosition != std::string::npos ) {
			layoutName = layoutName.substr( 0, genericPosition );
		}
		if( this->currentModule != nullptr ) {
			std::unordered_map<std::string, TypeLayoutDescriptor>::iterator layoutIterator = this->currentModule->typeLayoutTable.find( layoutName );
			if( layoutIterator != this->currentModule->typeLayoutTable.end() &&
				layoutIterator->second.typeSizeInBytes > 0 ) {
				return layoutIterator->second.typeSizeInBytes;
			}
		}
		return 8;
	}
	
	MIRVariableIdentifier MIRLowering::lowerBinaryOperation( hir::HIRBinaryOperation& hirBinaryOp ) {
		if( hirBinaryOp.operatorKind == token::Type::KeywordAnd || hirBinaryOp.operatorKind == token::Type::KeywordOr ) {
			return this->lowerLogicalOperation( hirBinaryOp );
		}
		MIRVariableIdentifier leftVariable = this->lowerExpression( hirBinaryOp.leftOperand );
		MIRVariableIdentifier rightVariable = this->lowerExpression( hirBinaryOp.rightOperand );
		if( hirBinaryOp.operatorKind == token::Type::KeywordIn ) {
			semantic::TypeSharedPointer rightSideType = hirBinaryOp.rightOperand != nullptr ? hirBinaryOp.rightOperand->resolvedType : nullptr;
			std::string ownerClassName = "";
			if( rightSideType != nullptr ) {
				semantic::TypeSharedPointer resolvedRightType = rightSideType;
				if( resolvedRightType->kind == semantic::Type::Kind::Optional ) {
					semantic::OptionalType* optionalType = static_cast<semantic::OptionalType*>( resolvedRightType.get() );
					if( optionalType->inner != nullptr ) {
						resolvedRightType = optionalType->inner;
					}
				}
				if( resolvedRightType->kind == semantic::Type::Kind::String ) {
					ownerClassName = semantic::qualname::classes::string::Qualified;
				}
				else {
					ownerClassName = resolvedRightType->qualified.empty() == false ? resolvedRightType->qualified : resolvedRightType->name;
				}
				size_t genericBracketPosition = ownerClassName.find( '<' );
				if( genericBracketPosition != std::string::npos ) {
					ownerClassName = ownerClassName.substr( 0, genericBracketPosition );
				}
				if( resolvedRightType->kind == semantic::Type::Kind::Interface ) {
					std::string interfaceQualifiedName = resolvedRightType->qualified.empty() == false ? resolvedRightType->qualified : resolvedRightType->name;
					size_t interfaceGenericPosition = interfaceQualifiedName.find( '<' );
					if( interfaceGenericPosition != std::string::npos ) {
						interfaceQualifiedName = interfaceQualifiedName.substr( 0, interfaceGenericPosition );
					}
					if( interfaceQualifiedName.empty() == false ) {
						ownerClassName = interfaceQualifiedName;
					}
				}
				else if( this->typeRegistry != nullptr ) {
					semantic::TypeSharedPointer resolvedOwnerType = this->typeRegistry->lookupType( ownerClassName );
					if( resolvedOwnerType == nullptr ) {
						resolvedOwnerType = this->typeRegistry->lookupType( resolvedRightType->name );
					}
					if( resolvedOwnerType != nullptr && resolvedOwnerType->qualified.empty() == false ) {
						ownerClassName = resolvedOwnerType->qualified;
						size_t genericPosition = ownerClassName.find( '<' );
						if( genericPosition != std::string::npos ) {
							ownerClassName = ownerClassName.substr( 0, genericPosition );
						}
					}
				}
			}
			if( ownerClassName.empty() && this->currentFunction != nullptr ) {
				std::unordered_map<MIRVariableIdentifier, MIRVariableDescriptor>::iterator descriptorIterator = this->currentFunction->variableDescriptorTable.find( rightVariable );
				if( descriptorIterator != this->currentFunction->variableDescriptorTable.end() && descriptorIterator->second.variableType != nullptr ) {
					ownerClassName = descriptorIterator->second.variableType->qualified.empty() == false ? descriptorIterator->second.variableType->qualified : descriptorIterator->second.variableType->name;
					size_t genericPosition = ownerClassName.find( '<' );
					if( genericPosition != std::string::npos ) {
						ownerClassName = ownerClassName.substr( 0, genericPosition );
					}
				}
			}
			std::string calledFunctionQualifiedName = semantic::qualname::interfaces::indexable::methods::Contains;
			if( ownerClassName.empty() == false ) {
				calledFunctionQualifiedName = fmt::format( "{}.{}", ownerClassName, semantic::qualname::interfaces::indexable::methods::Contains );
			}
			bool useInvoke = ( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER );
			MIRInstruction callInstruction( useInvoke ? MIRInstructionKind::InvokeFunction : MIRInstructionKind::CallFunction );
			callInstruction.calledFunctionQualifiedName = calledFunctionQualifiedName;
			callInstruction.sourceOperands.push_back( rightVariable );
			callInstruction.sourceOperands.push_back( leftVariable );
			callInstruction.operandType = hirBinaryOp.resolvedType;
			callInstruction.sourceLocation = hirBinaryOp.sourceLocation;
			callInstruction.landingPadTarget = this->activeLandingPad;
			MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
				"_contains", hirBinaryOp.resolvedType, false
			);
			callInstruction.destinationVariable = resultVariable;
			return this->emitInstruction( callInstruction );
		}
		MIRInstructionKind instructionKind = MIRInstructionKind::NoOperation;
		std::function<bool( const semantic::TypeSharedPointer& )> isFloatType = []( const semantic::TypeSharedPointer& type ) -> bool {
			return type != nullptr &&
				( type->kind == semantic::Type::Kind::Float ||
				  ( type->kind == semantic::Type::Kind::Class &&
				    ( type->name == semantic::qualname::classes::Float::Name || type->name == semantic::qualname::classes::Double::Name ||
				      type->name == semantic::qualname::classes::f32::Name || type->name == semantic::qualname::classes::f64::Name ) ) );
		};
		bool isFloatOperation = isFloatType( hirBinaryOp.resolvedType ) ||
			isFloatType( hirBinaryOp.leftOperand->resolvedType ) ||
			isFloatType( hirBinaryOp.rightOperand->resolvedType );
		if( isFloatOperation == false ) {
			if( hirBinaryOp.leftOperand->nodeKind == hir::HIRNodeKind::FloatLiteral ||
				hirBinaryOp.rightOperand->nodeKind == hir::HIRNodeKind::FloatLiteral ) {
				isFloatOperation = true;
			}
		}
		if( isFloatOperation == false ) {
			if( this->currentFunction->variableDescriptorTable.count( leftVariable ) > 0 ) {
				isFloatOperation = isFloatType( this->currentFunction->variableDescriptorTable[leftVariable].variableType );
			}
		}
		if( isFloatOperation == false ) {
			if( this->currentFunction->variableDescriptorTable.count( rightVariable ) > 0 ) {
				isFloatOperation = isFloatType( this->currentFunction->variableDescriptorTable[rightVariable].variableType );
			}
		}
		std::function<bool( const semantic::TypeSharedPointer& )> isStringType = []( const semantic::TypeSharedPointer& type ) -> bool {
			return type != nullptr &&
				( type->kind == semantic::Type::Kind::String ||
				  ( type->kind == semantic::Type::Kind::Class && type->name == semantic::qualname::classes::string::Name ) );
		};
		std::function<bool( const hir::HIRNodeSharedPointer& )> isStringHIRNode = [&]( const hir::HIRNodeSharedPointer& node ) -> bool {
			if( node == nullptr ) { return false; }
			if( node->nodeKind == hir::HIRNodeKind::StringLiteral ) { return true; }
			if( isStringType( node->resolvedType ) ) { return true; }
			return false;
		};
		std::function<bool( MIRVariableIdentifier )> isStringMIRVariable = [&]( MIRVariableIdentifier variable ) -> bool {
			std::unordered_map<MIRVariableIdentifier, MIRVariableDescriptor>::iterator descriptorIterator = this->currentFunction->variableDescriptorTable.find( variable );
			if( descriptorIterator != this->currentFunction->variableDescriptorTable.end() ) {
				return isStringType( descriptorIterator->second.variableType );
			}
			return false;
		};
		bool isStringOperation = isStringType( hirBinaryOp.resolvedType );
		bool hasStringOperands = isStringType( hirBinaryOp.leftOperand->resolvedType ) ||
			isStringType( hirBinaryOp.rightOperand->resolvedType );
		bool hasStringHIRNodes = isStringHIRNode( hirBinaryOp.leftOperand ) ||
			isStringHIRNode( hirBinaryOp.rightOperand );
		bool hasStringMIRVariables = isStringMIRVariable( leftVariable ) ||
			isStringMIRVariable( rightVariable );
		bool isStringContext = isStringOperation || hasStringOperands ||
			hasStringHIRNodes || hasStringMIRVariables;
		if( isStringContext && hirBinaryOp.operatorKind == token::Type::Plus ) {
			semantic::TypeSharedPointer concatResultType = hirBinaryOp.resolvedType;
			if( concatResultType == nullptr ) {
				concatResultType = std::make_shared<semantic::Type>( semantic::Type::Kind::String, semantic::qualname::classes::string::Name );
			}
			MIRInstruction concatInstruction( MIRInstructionKind::CallFunction );
			concatInstruction.calledFunctionQualifiedName = semantic::qualname::classes::string::methods::Concat;
			concatInstruction.sourceOperands.push_back( leftVariable );
			concatInstruction.sourceOperands.push_back( rightVariable );
			concatInstruction.operandType = concatResultType;
			concatInstruction.sourceLocation = hirBinaryOp.sourceLocation;
			MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
				"_concat", concatResultType, false
			);
			concatInstruction.destinationVariable = resultVariable;
			return this->emitInstruction( concatInstruction );
		}
		if( isStringContext &&
			( hirBinaryOp.operatorKind == token::Type::Equal ||
			  hirBinaryOp.operatorKind == token::Type::NotEqual ) ) {
			MIRInstruction equalsCall( MIRInstructionKind::CallFunction );
			equalsCall.calledFunctionQualifiedName = semantic::qualname::interfaces::equatable::methods::Equals;
			equalsCall.sourceOperands.push_back( leftVariable );
			equalsCall.sourceOperands.push_back( rightVariable );
			equalsCall.operandType = hirBinaryOp.resolvedType;
			equalsCall.sourceLocation = hirBinaryOp.sourceLocation;
			MIRVariableIdentifier equalsResult = this->currentFunction->allocateVariable(
				"_streq", hirBinaryOp.resolvedType, false
			);
			equalsCall.destinationVariable = equalsResult;
			this->emitInstruction( equalsCall );
			if( hirBinaryOp.operatorKind == token::Type::NotEqual ) {
				MIRInstruction negateInstruction( MIRInstructionKind::LogicalNot );
				negateInstruction.sourceOperands.push_back( equalsResult );
				negateInstruction.operandType = hirBinaryOp.resolvedType;
				negateInstruction.sourceLocation = hirBinaryOp.sourceLocation;
				MIRVariableIdentifier negatedResult = this->currentFunction->allocateVariable(
					"_strne", hirBinaryOp.resolvedType, false
				);
				negateInstruction.destinationVariable = negatedResult;
				return this->emitInstruction( negateInstruction );
			}
			return equalsResult;
		}
		semantic::TypeSharedPointer leftType = hirBinaryOp.leftOperand->resolvedType;
		if( leftType != nullptr && leftType->kind == semantic::Type::Kind::Class ) {
			semantic::ClassTypeSharedPointer leftClassType = std::static_pointer_cast<semantic::ClassType>( leftType );
			for( const semantic::qualname::OperatorMapping& mapping : semantic::qualname::FullOperatorMappings ) {
				if( mapping.tokenType != ( int ) hirBinaryOp.operatorKind ) {
					continue;
				}
				if( leftClassType->implementsInterface( mapping.interfaceQualified ) == false ) {
					break;
				}
				std::string operatorTypeName = leftType->name;
				size_t operatorGenericPos = operatorTypeName.find( '<' );
				if( operatorGenericPos != std::string::npos ) {
					operatorTypeName = operatorTypeName.substr( 0, operatorGenericPos );
				}
				std::string qualifiedMethodName = fmt::format( "{}.{}", operatorTypeName, mapping.methodName );
				MIRInstruction methodCall( MIRInstructionKind::CallFunction );
				methodCall.calledFunctionQualifiedName = qualifiedMethodName;
				methodCall.sourceOperands.push_back( leftVariable );
				methodCall.sourceOperands.push_back( rightVariable );
				methodCall.operandType = hirBinaryOp.resolvedType;
				methodCall.sourceLocation = hirBinaryOp.sourceLocation;
				MIRVariableIdentifier callResult = this->currentFunction->allocateVariable(
					"_op_result", hirBinaryOp.resolvedType, false
				);
				methodCall.destinationVariable = callResult;
				this->emitInstruction( methodCall );
				if( mapping.negateResult ) {
					MIRInstruction negateInstruction( MIRInstructionKind::LogicalNot );
					negateInstruction.sourceOperands.push_back( callResult );
					negateInstruction.operandType = hirBinaryOp.resolvedType;
					MIRVariableIdentifier negatedResult = this->currentFunction->allocateVariable(
						"_op_neq", hirBinaryOp.resolvedType, false
					);
					negateInstruction.destinationVariable = negatedResult;
					return this->emitInstruction( negateInstruction );
				}
				return callResult;
			}
		}
		if( leftType != nullptr && leftType->kind == semantic::Type::Kind::Pointer &&
			( hirBinaryOp.operatorKind == token::Type::Plus || hirBinaryOp.operatorKind == token::Type::Minus ) ) {
			semantic::PointerTypeSharedPointer pointerType = std::static_pointer_cast<semantic::PointerType>( leftType );
			int elementSize = this->typeSizeInBytes( pointerType->inner );
			if( elementSize > 1 ) {
				semantic::TypeSharedPointer i64Type = this->typeRegistry != nullptr ? this->typeRegistry->getInteger64() : nullptr;
				MIRInstruction strideConstant( MIRInstructionKind::ConstantInteger );
				strideConstant.integerConstantValue = static_cast<uint64_t>( elementSize );
				strideConstant.operandType = i64Type;
				strideConstant.sourceLocation = hirBinaryOp.sourceLocation;
				strideConstant.destinationVariable = this->currentFunction->allocateVariable( "_ptr_stride", i64Type, false );
				MIRVariableIdentifier strideVariable = this->emitInstruction( strideConstant );
				MIRInstruction scaleInstruction( MIRInstructionKind::MultiplyInteger );
				scaleInstruction.sourceOperands.push_back( rightVariable );
				scaleInstruction.sourceOperands.push_back( strideVariable );
				scaleInstruction.operandType = i64Type;
				scaleInstruction.sourceLocation = hirBinaryOp.sourceLocation;
				scaleInstruction.destinationVariable = this->currentFunction->allocateVariable( "_ptr_offset", i64Type, false );
				rightVariable = this->emitInstruction( scaleInstruction );
			}
		}
		switch( hirBinaryOp.operatorKind ) {
			case token::Type::Plus:
				instructionKind = isFloatOperation ? MIRInstructionKind::AddFloat : MIRInstructionKind::AddInteger;
				break;
			case token::Type::Minus:
				instructionKind = isFloatOperation ? MIRInstructionKind::SubtractFloat : MIRInstructionKind::SubtractInteger;
				break;
			case token::Type::Star:
				instructionKind = isFloatOperation ? MIRInstructionKind::MultiplyFloat : MIRInstructionKind::MultiplyInteger;
				break;
			case token::Type::Slash:
				instructionKind = isFloatOperation ? MIRInstructionKind::DivideFloat : MIRInstructionKind::DivideInteger;
				break;
			case token::Type::Percent:          instructionKind = MIRInstructionKind::ModuloInteger; break;
			case token::Type::Power:
				instructionKind = isFloatOperation ? MIRInstructionKind::PowerFloat : MIRInstructionKind::PowerInteger;
				break;
			case token::Type::Ampersand:        instructionKind = MIRInstructionKind::BitwiseAnd; break;
			case token::Type::Pipe:             instructionKind = MIRInstructionKind::BitwiseOr; break;
			case token::Type::Caret:            instructionKind = MIRInstructionKind::BitwiseXor; break;
			case token::Type::ShiftLeft:        instructionKind = MIRInstructionKind::ShiftLeft; break;
			case token::Type::ShiftRight:       instructionKind = MIRInstructionKind::ShiftRight; break;
			case token::Type::Equal:            instructionKind = MIRInstructionKind::CompareEqual; break;
			case token::Type::NotEqual:         instructionKind = MIRInstructionKind::CompareNotEqual; break;
			case token::Type::LessThan:         instructionKind = MIRInstructionKind::CompareLessThan; break;
			case token::Type::GreaterThan:      instructionKind = MIRInstructionKind::CompareGreaterThan; break;
			case token::Type::LessThanEqual:    instructionKind = MIRInstructionKind::CompareLessEqual; break;
			case token::Type::GreaterThanEqual: instructionKind = MIRInstructionKind::CompareGreaterEqual; break;
			case token::Type::KeywordAnd:       instructionKind = MIRInstructionKind::LogicalAnd; break;
			case token::Type::KeywordOr:        instructionKind = MIRInstructionKind::LogicalOr; break;
			case token::Type::KeywordIs:        instructionKind = MIRInstructionKind::CompareEqual; break;
			default:                            instructionKind = MIRInstructionKind::NoOperation; break;
		}
		MIRInstruction binaryInstruction( instructionKind );
		binaryInstruction.sourceOperands.push_back( leftVariable );
		binaryInstruction.sourceOperands.push_back( rightVariable );
		binaryInstruction.operandType = hirBinaryOp.resolvedType;
		binaryInstruction.sourceLocation = hirBinaryOp.sourceLocation;
		binaryInstruction.landingPadTarget = this->activeLandingPad;
		semantic::TypeSharedPointer resultType = hirBinaryOp.resolvedType;
		if( resultType == nullptr && isFloatOperation ) {
			resultType = std::make_shared<semantic::FloatType>( 64 ); resultType->name = semantic::qualname::classes::f64::Name; resultType->qualified = semantic::qualname::classes::f64::Qualified;
		}
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
			"_binop", resultType, false
		);
		binaryInstruction.destinationVariable = resultVariable;
		return this->emitInstruction( binaryInstruction );
	}
	
	MIRVariableIdentifier MIRLowering::normalizeBooleanValue( MIRVariableIdentifier valueVariable ) {
		semantic::TypeSharedPointer booleanType = std::make_shared<semantic::Type>(
			semantic::Type::Kind::Bool, semantic::qualname::classes::boolean::Name
		);
		MIRInstruction firstNot( MIRInstructionKind::LogicalNot );
		firstNot.sourceOperands.push_back( valueVariable );
		firstNot.destinationVariable = this->currentFunction->allocateVariable( "_not_value", booleanType, false );
		MIRVariableIdentifier firstResult = this->emitInstruction( firstNot );
		MIRInstruction secondNot( MIRInstructionKind::LogicalNot );
		secondNot.sourceOperands.push_back( firstResult );
		secondNot.destinationVariable = this->currentFunction->allocateVariable( "_boolean_value", booleanType, false );
		return this->emitInstruction( secondNot );
	}
	
	MIRVariableIdentifier MIRLowering::lowerLogicalOperation( hir::HIRBinaryOperation& hirBinaryOp ) {
		bool isConjunction = hirBinaryOp.operatorKind == token::Type::KeywordAnd;
		semantic::TypeSharedPointer booleanType = std::make_shared<semantic::Type>(
			semantic::Type::Kind::Bool, semantic::qualname::classes::boolean::Name
		);
		MIRVariableIdentifier leftVariable = this->lowerExpression( hirBinaryOp.leftOperand );
		MIRVariableIdentifier leftBoolean = this->normalizeBooleanValue( leftVariable );
		MIRVariableIdentifier resultSlot = this->currentFunction->allocateVariable( "_logical_result", booleanType, true );
		MIRInstruction allocateSlot( MIRInstructionKind::AllocateLocal );
		allocateSlot.destinationVariable = resultSlot;
		allocateSlot.operandType = booleanType;
		this->emitInstruction( allocateSlot );
		MIRInstruction storeLeft( MIRInstructionKind::StoreVariable );
		storeLeft.destinationVariable = resultSlot;
		storeLeft.sourceOperands.push_back( leftBoolean );
		this->emitInstruction( storeLeft );
		std::shared_ptr<MIRBasicBlock> rightBlock = this->currentFunction->createBasicBlock( "logical.right" );
		std::shared_ptr<MIRBasicBlock> mergeBlock = this->currentFunction->createBasicBlock( "logical.merge" );
		MIRInstruction branchInstruction( MIRInstructionKind::BranchConditional );
		branchInstruction.sourceOperands.push_back( leftBoolean );
		branchInstruction.trueBranchTarget = isConjunction ? rightBlock->blockIdentifier : mergeBlock->blockIdentifier;
		branchInstruction.falseBranchTarget = isConjunction ? mergeBlock->blockIdentifier : rightBlock->blockIdentifier;
		this->emitTerminator( branchInstruction );
		this->switchToBlock( rightBlock );
		MIRVariableIdentifier rightVariable = this->lowerExpression( hirBinaryOp.rightOperand );
		MIRVariableIdentifier rightBoolean = this->normalizeBooleanValue( rightVariable );
		MIRInstruction storeRight( MIRInstructionKind::StoreVariable );
		storeRight.destinationVariable = resultSlot;
		storeRight.sourceOperands.push_back( rightBoolean );
		this->emitInstruction( storeRight );
		MIRInstruction jumpToMerge( MIRInstructionKind::JumpUnconditional );
		jumpToMerge.trueBranchTarget = mergeBlock->blockIdentifier;
		this->emitTerminator( jumpToMerge );
		this->switchToBlock( mergeBlock );
		MIRInstruction loadResult( MIRInstructionKind::LoadVariable );
		loadResult.sourceOperands.push_back( resultSlot );
		loadResult.destinationVariable = this->currentFunction->allocateVariable( "_logical_value", booleanType, false );
		return this->emitInstruction( loadResult );
	}
	
	MIRVariableIdentifier MIRLowering::lowerUnaryOperation( hir::HIRUnaryOperation& hirUnaryOp ) {
		MIRVariableIdentifier operandVariable = this->lowerExpression( hirUnaryOp.operandExpression );
		semantic::TypeSharedPointer operandType = hirUnaryOp.operandExpression->resolvedType;
		if( operandType != nullptr && operandType->kind == semantic::Type::Kind::Class &&
			hirUnaryOp.operatorKind == token::Type::Minus ) {
			semantic::ClassTypeSharedPointer operandClassType = std::static_pointer_cast<semantic::ClassType>( operandType );
			if( operandClassType->implementsInterface( semantic::qualname::Negatable ) ) {
				std::string operandTypeName = operandType->name;
				size_t operandGenericPos = operandTypeName.find( '<' );
				if( operandGenericPos != std::string::npos ) {
					operandTypeName = operandTypeName.substr( 0, operandGenericPos );
				}
				std::string qualifiedMethodName = fmt::format( "{}.negate", operandTypeName );
				MIRInstruction methodCall( MIRInstructionKind::CallFunction );
				methodCall.calledFunctionQualifiedName = qualifiedMethodName;
				methodCall.sourceOperands.push_back( operandVariable );
				methodCall.operandType = hirUnaryOp.resolvedType;
				methodCall.sourceLocation = hirUnaryOp.sourceLocation;
				MIRVariableIdentifier callResult = this->currentFunction->allocateVariable( "_op_neg", hirUnaryOp.resolvedType, false );
				methodCall.destinationVariable = callResult;
				return this->emitInstruction( methodCall );
			}
		}
		MIRInstructionKind instructionKind = MIRInstructionKind::NoOperation;
		switch( hirUnaryOp.operatorKind ) {
			case token::Type::Minus: {
				bool isFloatNegate = hirUnaryOp.resolvedType != nullptr &&
					( hirUnaryOp.resolvedType->kind == semantic::Type::Kind::Float ||
					  ( hirUnaryOp.resolvedType->kind == semantic::Type::Kind::Class &&
					    ( hirUnaryOp.resolvedType->name == semantic::qualname::classes::Float::Name ||
					      hirUnaryOp.resolvedType->name == semantic::qualname::classes::Double::Name ||
					      hirUnaryOp.resolvedType->name == semantic::qualname::classes::f32::Name ||
					      hirUnaryOp.resolvedType->name == semantic::qualname::classes::f64::Name ) ) );
				instructionKind = isFloatNegate ? MIRInstructionKind::NegateFloat : MIRInstructionKind::NegateInteger;
				break;
			}
			case token::Type::Tilde:      instructionKind = MIRInstructionKind::BitwiseNot; break;
			case token::Type::KeywordNot: instructionKind = MIRInstructionKind::LogicalNot; break;
			case token::Type::Increment:
			case token::Type::Decrement: {
				MIRVariableIdentifier operandVariable = this->lowerExpression( hirUnaryOp.operandExpression );
				MIRVariableIdentifier storageVariable = INVALID_VARIABLE_IDENTIFIER;
				bool storageIsGlobal = false;
				std::string storageGlobalName;
				bool operandIsFieldAddress = false;
				if( hirUnaryOp.operandExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
					hir::HIRIdentifier& operandIdentifier = static_cast<hir::HIRIdentifier&>( *hirUnaryOp.operandExpression );
					std::unordered_map<std::string, MIRVariableIdentifier>::iterator storageLookup = this->variableNameMap.find( operandIdentifier.identifierName );
					if( storageLookup != this->variableNameMap.end() ) {
						storageVariable = storageLookup->second;
					}
				}
				else if( hirUnaryOp.operandExpression->nodeKind == hir::HIRNodeKind::FieldAccess ) {
					hir::HIRFieldAccess& fieldOperand = static_cast<hir::HIRFieldAccess&>( *hirUnaryOp.operandExpression );
					semantic::TypeSharedPointer fieldOperandType = fieldOperand.objectExpression != nullptr
						? fieldOperand.objectExpression->resolvedType : nullptr;
					if( fieldOperandType == nullptr && fieldOperand.objectExpression != nullptr &&
						fieldOperand.objectExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
						hir::HIRIdentifier& fieldOperandIdentifier = static_cast<hir::HIRIdentifier&>( *fieldOperand.objectExpression );
						if( this->typeRegistry != nullptr ) {
							semantic::TypeSharedPointer lookedUpType = this->typeRegistry->lookupType( fieldOperandIdentifier.identifierName );
							if( lookedUpType == nullptr ) {
								for( const std::pair<const std::string, semantic::TypeSharedPointer>& typeEntry : this->typeRegistry->getUserTypes() ) {
									if( typeEntry.second != nullptr && typeEntry.second->name == fieldOperandIdentifier.identifierName &&
										typeEntry.second->kind == semantic::Type::Kind::Class ) {
										lookedUpType = typeEntry.second;
										break;
									}
								}
							}
							if( lookedUpType != nullptr ) {
								fieldOperandType = lookedUpType;
							}
						}
					}
					if( fieldOperandType != nullptr && fieldOperandType->kind == semantic::Type::Kind::Class ) {
						semantic::ClassTypeSharedPointer fieldClassType = std::dynamic_pointer_cast<semantic::ClassType>( fieldOperandType );
						if( fieldClassType != nullptr ) {
							semantic::FieldInfo* fieldInfo = fieldClassType->findField( fieldOperand.fieldName );
							if( fieldInfo != nullptr && fieldInfo->isStatic ) {
								storageIsGlobal = true;
								storageGlobalName = fmt::format( "{}.{}", fieldOperandType->qualified.empty() == false
									? fieldOperandType->qualified
									: fieldOperandType->name, fieldOperand.fieldName );
							}
							else {
								operandIsFieldAddress = true;
								storageVariable = operandVariable;
							}
						}
					}
					else {
						// The owner type could not be resolved here, but a field
						// access still lowers to an address: treat it as one so
						// the increment result is stored back instead of dropped.
						operandIsFieldAddress = true;
						storageVariable = operandVariable;
					}
				}
				MIRVariableIdentifier oldValue = this->currentFunction->allocateVariable( "_incold", hirUnaryOp.resolvedType, false );
				if( operandIsFieldAddress ) {
					MIRInstruction loadOld( MIRInstructionKind::LoadVariable );
					loadOld.sourceOperands.push_back( operandVariable );
					loadOld.operandType = hirUnaryOp.resolvedType;
					loadOld.sourceLocation = hirUnaryOp.sourceLocation;
					loadOld.destinationVariable = oldValue;
					this->emitInstruction( loadOld );
				}
				else {
					MIRInstruction copyOld( MIRInstructionKind::CopyValue );
					copyOld.sourceOperands.push_back( operandVariable );
					copyOld.destinationVariable = oldValue;
					copyOld.operandType = hirUnaryOp.resolvedType;
					copyOld.sourceLocation = hirUnaryOp.sourceLocation;
					this->emitInstruction( copyOld );
				}
				MIRVariableIdentifier oneConst = this->currentFunction->allocateVariable( "_incone", hirUnaryOp.resolvedType, false );
				MIRInstruction loadOne( MIRInstructionKind::ConstantInteger );
				loadOne.integerConstantValue = 1;
				loadOne.destinationVariable = oneConst;
				loadOne.operandType = hirUnaryOp.resolvedType;
				loadOne.sourceLocation = hirUnaryOp.sourceLocation;
				this->emitInstruction( loadOne );
				bool isFloat = hirUnaryOp.resolvedType != nullptr &&
					( hirUnaryOp.resolvedType->kind == semantic::Type::Kind::Float ||
					  ( hirUnaryOp.resolvedType->kind == semantic::Type::Kind::Class &&
					    ( hirUnaryOp.resolvedType->name == semantic::qualname::classes::Float::Name ||
					      hirUnaryOp.resolvedType->name == semantic::qualname::classes::Double::Name ||
					      hirUnaryOp.resolvedType->name == semantic::qualname::classes::f32::Name ||
					      hirUnaryOp.resolvedType->name == semantic::qualname::classes::f64::Name ) ) );
				MIRInstructionKind arithmeticKind = hirUnaryOp.operatorKind == token::Type::Increment
					? ( isFloat ? MIRInstructionKind::AddFloat : MIRInstructionKind::AddInteger )
					: ( isFloat ? MIRInstructionKind::SubtractFloat : MIRInstructionKind::SubtractInteger );
				MIRVariableIdentifier newValue = this->currentFunction->allocateVariable( "_incnew", hirUnaryOp.resolvedType, false );
				MIRInstruction addSub( arithmeticKind );
				addSub.sourceOperands.push_back( oldValue );
				addSub.sourceOperands.push_back( oneConst );
				addSub.destinationVariable = newValue;
				addSub.operandType = hirUnaryOp.resolvedType;
				addSub.sourceLocation = hirUnaryOp.sourceLocation;
				this->emitInstruction( addSub );
				if( storageIsGlobal ) {
					MIRInstruction storeBack( MIRInstructionKind::StoreVariable );
					storeBack.calledFunctionQualifiedName = fmt::format( "@{}", storageGlobalName );
					storeBack.sourceOperands.push_back( newValue );
					storeBack.sourceLocation = hirUnaryOp.sourceLocation;
					this->emitInstruction( storeBack );
				}
				else if( storageVariable != INVALID_VARIABLE_IDENTIFIER ) {
					MIRInstruction storeBack( MIRInstructionKind::StoreVariable );
					storeBack.destinationVariable = storageVariable;
					storeBack.sourceOperands.push_back( newValue );
					storeBack.operandType = hirUnaryOp.resolvedType;
					storeBack.sourceLocation = hirUnaryOp.sourceLocation;
					this->emitInstruction( storeBack );
				}
				return hirUnaryOp.isPrefixOperator ? newValue : oldValue;
			}
			default:
				instructionKind = MIRInstructionKind::NoOperation;
				break;
		}
		MIRInstruction unaryInstruction( instructionKind );
		unaryInstruction.sourceOperands.push_back( operandVariable );
		unaryInstruction.operandType = hirUnaryOp.resolvedType;
		unaryInstruction.sourceLocation = hirUnaryOp.sourceLocation;
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_unop", hirUnaryOp.resolvedType, false );
		unaryInstruction.destinationVariable = resultVariable;
		return this->emitInstruction( unaryInstruction );
	}
	
	std::string MIRLowering::resolveParentConstructorName( const std::string& parentClassName, size_t argumentCount ) {
		std::string walkerName = parentClassName;
		std::unordered_set<std::string> visitedNames;
		while( walkerName.empty() == false && visitedNames.count( walkerName ) == 0 ) {
			visitedNames.insert( walkerName );
			std::string baseName = walkerName;
			size_t bracketPosition = baseName.find( '<' );
			if( bracketPosition != std::string::npos ) {
				baseName = baseName.substr( 0, bracketPosition );
			}
			std::string shortName = baseName;
			size_t lastDotPosition = shortName.rfind( '.' );
			if( lastDotPosition != std::string::npos ) {
				shortName = shortName.substr( lastDotPosition + 1 );
			}
			if( this->currentModule != nullptr ) {
				for( const std::shared_ptr<MIRFunctionDefinition>& functionDefinition : this->currentModule->functionDefinitions ) {
					if( functionDefinition == nullptr ) {
						continue;
					}
					if( functionDefinition->ownerClassQualifiedName != baseName || functionDefinition->functionName != shortName ) {
						continue;
					}
					if( functionDefinition->parameterVariableIdentifiers.size() == argumentCount + 1 ) {
						return fmt::format( "{}.{}", baseName, shortName );
					}
				}
			}
			semantic::TypeSharedPointer walkerType = this->typeRegistry != nullptr
				? this->typeRegistry->lookupType( baseName ) : nullptr;
			if( walkerType == nullptr || walkerType->kind != semantic::Type::Kind::Class ) {
				break;
			}
			semantic::ClassType* walkerClass = static_cast<semantic::ClassType*>( walkerType.get() );
			if( walkerClass->baseClass == nullptr || walkerClass->baseClass->kind != semantic::Type::Kind::Class ) {
				break;
			}
			walkerName = walkerClass->baseClass->qualified.empty() == false
				? walkerClass->baseClass->qualified : walkerClass->baseClass->name;
		}
		std::string fallbackShortName = parentClassName;
		size_t fallbackDotPosition = fallbackShortName.rfind( '.' );
		if( fallbackDotPosition != std::string::npos ) {
			fallbackShortName = fallbackShortName.substr( fallbackDotPosition + 1 );
		}
		return fmt::format( "{}.{}", parentClassName, fallbackShortName );
	}
	
	MIRVariableIdentifier MIRLowering::lowerFunctionCall( hir::HIRFunctionCall& hirCall ) {
		std::vector<MIRVariableIdentifier> argumentVariables;
		for( const hir::HIRNodeSharedPointer& argument : hirCall.callArguments ) {
			argumentVariables.push_back( this->lowerExpression( argument ) );
		}
		bool useInvoke = ( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER );
		MIRInstruction callInstruction( useInvoke ? MIRInstructionKind::InvokeFunction : MIRInstructionKind::CallFunction );
		if( hirCall.calleeExpression != nullptr ) {
			if( hirCall.calleeExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
				hir::HIRIdentifier& calleeIdentifier = static_cast<hir::HIRIdentifier&>( *hirCall.calleeExpression );
				if( calleeIdentifier.qualifiedScopeName.empty() == false ) {
					callInstruction.calledFunctionQualifiedName = calleeIdentifier.qualifiedScopeName;
				}
				else {
					callInstruction.calledFunctionQualifiedName = calleeIdentifier.identifierName;
				}
			}
			else if( hirCall.calleeExpression->nodeKind == hir::HIRNodeKind::ParentReference ) {
				if( this->currentParentClassName.empty() == false ) {
					callInstruction.calledFunctionQualifiedName = this->resolveParentConstructorName(
						this->currentParentClassName, hirCall.callArguments.size()
					);
					std::unordered_map<std::string, MIRVariableIdentifier>::iterator selfLookup = this->variableNameMap.find( semantic::qualname::identifier::Self );
					if( selfLookup != this->variableNameMap.end() ) {
						argumentVariables.insert( argumentVariables.begin(), selfLookup->second );
					}
				}
			}
		}
		callInstruction.sourceOperands = std::move( argumentVariables );
		std::unordered_map<std::string, std::vector<std::string>>::iterator captureIt = this->nestedFunctionCaptures.find( callInstruction.calledFunctionQualifiedName );
		if( captureIt != this->nestedFunctionCaptures.end() ) {
			for( const std::string& captureName : captureIt->second ) {
				std::unordered_map<std::string, MIRVariableIdentifier>::iterator varIt = this->variableNameMap.find( captureName );
				if( varIt != this->variableNameMap.end() ) {
					callInstruction.sourceOperands.push_back( varIt->second );
				}
			}
		}
		callInstruction.operandType = hirCall.resolvedType;
		callInstruction.sourceLocation = hirCall.sourceLocation;
		for( const std::pair<std::string, hir::HIRNodeSharedPointer>& keywordArgument : hirCall.keywordArguments ) {
			callInstruction.keywordArgumentKeys.push_back( keywordArgument.first );
			MIRVariableIdentifier valueVariable = this->lowerExpression( keywordArgument.second );
			callInstruction.keywordArgumentValues.push_back( valueVariable );
		}
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_call", hirCall.resolvedType, false );
		callInstruction.destinationVariable = resultVariable;
		if( useInvoke ) {
			std::shared_ptr<MIRBasicBlock> continuationBlock = this->currentFunction->createBasicBlock( "invoke.cont" );
			callInstruction.trueBranchTarget = continuationBlock->blockIdentifier;
			callInstruction.landingPadTarget = this->activeLandingPad;
			this->emitTerminator( callInstruction );
			this->switchToBlock( continuationBlock );
			return resultVariable;
		}
		return this->emitInstruction( callInstruction );
	}
	
	std::string MIRLowering::resolveMethodGeneratorBaseName( hir::HIRMethodCall& methodCall ) {
		std::string ownerClassName;
		if( methodCall.receiverObject != nullptr ) {
			semantic::TypeSharedPointer receiverType = methodCall.receiverObject->resolvedType;
			if( receiverType == nullptr &&
				methodCall.receiverObject->nodeKind == hir::HIRNodeKind::Identifier ) {
				hir::HIRIdentifier& ident = static_cast<hir::HIRIdentifier&>( *methodCall.receiverObject );
				std::unordered_map<std::string, MIRVariableIdentifier>::iterator variableLookup = this->variableNameMap.find( ident.identifierName );
				if( variableLookup != this->variableNameMap.end() &&
					this->currentFunction != nullptr ) {
					std::unordered_map<MIRVariableIdentifier, MIRVariableDescriptor>::const_iterator descriptorLookup = this->currentFunction->variableDescriptorTable.find( variableLookup->second );
					if( descriptorLookup != this->currentFunction->variableDescriptorTable.end() &&
						descriptorLookup->second.variableType != nullptr ) {
						receiverType = descriptorLookup->second.variableType;
					}
				}
			}
			if( receiverType != nullptr ) {
				ownerClassName = receiverType->qualified.empty() == false ? receiverType->qualified : receiverType->name;
				size_t genericPosition = ownerClassName.find( '<' );
				if( genericPosition != std::string::npos ) {
					ownerClassName = ownerClassName.substr( 0, genericPosition );
				}
			}
		}
		return fmt::format( "{}.{}", ownerClassName, methodCall.methodName );
	}
	
	MIRVariableIdentifier MIRLowering::lowerMethodCall( hir::HIRMethodCall& hirMethodCall ) {
		MIRVariableIdentifier receiverVariable = this->lowerExpression( hirMethodCall.receiverObject );
		if( receiverVariable == INVALID_VARIABLE_IDENTIFIER ) {
			return INVALID_VARIABLE_IDENTIFIER;
		}
		std::vector<MIRVariableIdentifier> argumentVariables;
		argumentVariables.push_back( receiverVariable );
		for( const hir::HIRNodeSharedPointer& argument : hirMethodCall.callArguments ) {
			argumentVariables.push_back( this->lowerExpression( argument ) );
		}
		bool useInvoke = ( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER );
		MIRInstruction callInstruction( useInvoke ? MIRInstructionKind::InvokeFunction : MIRInstructionKind::CallFunction );
		std::string ownerClassName;
		semantic::TypeSharedPointer callResultType = hirMethodCall.resolvedType;
		if( hirMethodCall.receiverObject != nullptr &&
			hirMethodCall.receiverObject->resolvedType != nullptr ) {
			semantic::TypeSharedPointer receiverType = hirMethodCall.receiverObject->resolvedType;
			if( receiverType->kind == semantic::Type::Kind::Optional ) {
				semantic::OptionalType* optionalType = static_cast<semantic::OptionalType*>( receiverType.get() );
				if( optionalType->inner != nullptr ) {
					receiverType = optionalType->inner;
				}
			}
			if( receiverType->kind == semantic::Type::Kind::String ) {
				ownerClassName = semantic::qualname::classes::string::Qualified;
			}
			else {
				ownerClassName = receiverType->qualified.empty() == false
					? receiverType->qualified
					: receiverType->name;
			}
			size_t genericBracketPosition = ownerClassName.find( '<' );
			if( genericBracketPosition != std::string::npos ) {
				ownerClassName = ownerClassName.substr( 0, genericBracketPosition );
			}
			if( receiverType->kind == semantic::Type::Kind::None ) {
				if( this->typeRegistry != nullptr ) {
					semantic::TypeSharedPointer noneTypeResolved = this->typeRegistry->lookupType( semantic::qualname::classes::nonetype::Name );
					if( noneTypeResolved != nullptr && noneTypeResolved->qualified.empty() == false ) {
						ownerClassName = noneTypeResolved->qualified;
						size_t noneGenericPos = ownerClassName.find( '<' );
						if( noneGenericPos != std::string::npos ) {
							ownerClassName = ownerClassName.substr( 0, noneGenericPos );
						}
					}
				}
			}
			if( receiverType->kind == semantic::Type::Kind::Interface ) {
				semantic::InterfaceType* receiverInterface = static_cast<semantic::InterfaceType*>( receiverType.get() );
				std::string interfaceQualifiedName = receiverInterface->qualified.empty()
					? receiverInterface->name : receiverInterface->qualified;
				size_t interfaceGenericPosition = interfaceQualifiedName.find( '<' );
				if( interfaceGenericPosition != std::string::npos ) {
					interfaceQualifiedName = interfaceQualifiedName.substr( 0, interfaceGenericPosition );
				}
				if( interfaceQualifiedName.empty() == false ) {
					ownerClassName = interfaceQualifiedName;
				}
				if( callResultType != nullptr && callResultType->kind == semantic::Type::Kind::GenericParameter ) {
					for( size_t parameterIndex = 0; parameterIndex < receiverInterface->genericParameters.size(); parameterIndex++ ) {
						const semantic::TypeSharedPointer& parameterType = receiverInterface->genericParameters[parameterIndex];
						if( parameterType != nullptr && parameterType->name == callResultType->name ) {
							std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator substitutionIterator = receiverInterface->typeSubstitutions.find( parameterType->name );
							if( substitutionIterator != receiverInterface->typeSubstitutions.end() &&
								substitutionIterator->second != nullptr ) {
								callResultType = substitutionIterator->second;
							}
							break;
						}
					}
				}
			}
			if( receiverType->kind == semantic::Type::Kind::GenericParameter ) {
				bool resolved = false;
				if( this->currentClassName.empty() == false ) {
					std::unordered_map<std::string, std::unordered_map<std::string, std::string>>::iterator classIt = this->genericClassSubstitutions.find( this->currentClassName );
					if( classIt != this->genericClassSubstitutions.end() ) {
						std::unordered_map<std::string, std::string>::iterator paramIt = classIt->second.find( ownerClassName );
						if( paramIt != classIt->second.end() ) {
							ownerClassName = paramIt->second;
							resolved = true;
						}
					}
				}
				if( resolved == false ) {
					semantic::GenericParameterType* genericParam = dynamic_cast<semantic::GenericParameterType*>( receiverType.get() );
					if( genericParam != nullptr && genericParam->constraints.empty() == false ) {
						for( const semantic::TypeSharedPointer& constraint : genericParam->constraints ) {
							if( constraint != nullptr && constraint->kind == semantic::Type::Kind::Interface ) {
								ownerClassName = constraint->qualified.empty() == false ? constraint->qualified : constraint->name;
								size_t genPos = ownerClassName.find( '<' );
								if( genPos != std::string::npos ) {
									ownerClassName = ownerClassName.substr( 0, genPos );
								}
								resolved = true;
								break;
							}
						}
					}
				}
				if( resolved == false ) {
					ownerClassName = "";
				}
			}
			if( receiverType->kind == semantic::Type::Kind::Interface &&
				this->currentClassName.empty() == false ) {
				std::unordered_map<std::string, std::unordered_map<std::string, std::string>>::iterator classIt = this->genericClassSubstitutions.find( this->currentClassName );
				if( classIt != this->genericClassSubstitutions.end() ) {
					for( const std::pair<const std::string, std::string>& substitution : classIt->second ) {
						if( this->typeRegistry != nullptr ) {
							semantic::TypeSharedPointer concreteType = this->typeRegistry->lookupType( substitution.second );
							if( concreteType != nullptr && concreteType->kind == semantic::Type::Kind::Class ) {
								semantic::ClassType* concreteClass = static_cast<semantic::ClassType*>( concreteType.get() );
								for( const semantic::TypeSharedPointer& implementedInterface : concreteClass->interfaces ) {
									if( implementedInterface != nullptr && implementedInterface->name == ownerClassName ) {
										ownerClassName = substitution.second;
										goto interfaceResolved;
									}
								}
							}
						}
					}
					interfaceResolved:;
				}
			}
			if( this->typeRegistry != nullptr ) {
				semantic::TypeSharedPointer resolvedOwnerType = this->typeRegistry->lookupType( ownerClassName );
				if( resolvedOwnerType != nullptr && resolvedOwnerType->qualified.empty() == false ) {
					ownerClassName = resolvedOwnerType->qualified;
					size_t genericPos = ownerClassName.find( '<' );
					if( genericPos != std::string::npos ) {
						ownerClassName = ownerClassName.substr( 0, genericPos );
					}
				}
			}
		}
		if( ownerClassName.empty() && hirMethodCall.receiverObject != nullptr ) {
			if( hirMethodCall.receiverObject->nodeKind == hir::HIRNodeKind::SelfReference ) {
				ownerClassName = this->currentClassName;
			}
			else if( hirMethodCall.receiverObject->nodeKind == hir::HIRNodeKind::FieldAccess ) {
				hir::HIRFieldAccess& fieldAccess = static_cast<hir::HIRFieldAccess&>( *hirMethodCall.receiverObject );
				std::string objectClassName;
				if( fieldAccess.objectExpression != nullptr ) {
					if( fieldAccess.objectExpression->resolvedType != nullptr ) {
						objectClassName = fieldAccess.objectExpression->resolvedType->name;
					}
					else if( fieldAccess.objectExpression->nodeKind == hir::HIRNodeKind::SelfReference ) {
						objectClassName = this->currentClassName;
					}
				}
				if( objectClassName.empty() == false ) {
					size_t genericPosition = objectClassName.find( '<' );
					if( genericPosition != std::string::npos ) {
						objectClassName = objectClassName.substr( 0, genericPosition );
					}
					std::unordered_map<std::string, TypeLayoutDescriptor>::iterator layoutIterator = this->currentModule->typeLayoutTable.find( objectClassName );
					if( layoutIterator != this->currentModule->typeLayoutTable.end() ) {
						TypeLayoutDescriptor& layout = layoutIterator->second;
						for( size_t fieldIndex = 0; fieldIndex < layout.fieldNames.size(); fieldIndex++ ) {
							if( layout.fieldNames[fieldIndex] == fieldAccess.fieldName &&
								fieldIndex < layout.fieldTypes.size() &&
								layout.fieldTypes[fieldIndex] != nullptr ) {
								ownerClassName = layout.fieldTypes[fieldIndex]->qualified.empty() == false
									? layout.fieldTypes[fieldIndex]->qualified
									: layout.fieldTypes[fieldIndex]->name;
								size_t genericPosition2 = ownerClassName.find( '<' );
								if( genericPosition2 != std::string::npos ) {
									ownerClassName = ownerClassName.substr( 0, genericPosition2 );
								}
								break;
							}
						}
					}
				}
			}
			else if( hirMethodCall.receiverObject->nodeKind == hir::HIRNodeKind::Identifier ) {
				if( this->currentFunction->variableDescriptorTable.count( receiverVariable ) > 0 ) {
					MIRVariableDescriptor& descriptor = this->currentFunction->variableDescriptorTable[receiverVariable];
					if( descriptor.variableType != nullptr &&
						descriptor.variableType->kind != semantic::Type::Kind::GenericParameter ) {
						ownerClassName = descriptor.variableType->qualified.empty() == false
							? descriptor.variableType->qualified
							: descriptor.variableType->name;
						size_t genericPosition = ownerClassName.find( '<' );
						if( genericPosition != std::string::npos ) {
							ownerClassName = ownerClassName.substr( 0, genericPosition );
						}
					}
				}
				if( ownerClassName.empty() && this->typeRegistry != nullptr ) {
					hir::HIRIdentifier& identifierNode = static_cast<hir::HIRIdentifier&>( *hirMethodCall.receiverObject );
					semantic::TypeSharedPointer typeByName = this->typeRegistry->lookupType( identifierNode.identifierName );
					if( typeByName != nullptr && typeByName->kind == semantic::Type::Kind::Class ) {
						ownerClassName = typeByName->qualified.empty() == false
							? typeByName->qualified : typeByName->name;
						size_t genericPosition = ownerClassName.find( '<' );
						if( genericPosition != std::string::npos ) {
							ownerClassName = ownerClassName.substr( 0, genericPosition );
						}
					}
				}
			}
		}
		if( ownerClassName.empty() == false ) {
			callInstruction.calledFunctionQualifiedName = fmt::format( "{}.{}", ownerClassName, hirMethodCall.methodName );
		}
		else {
			callInstruction.calledFunctionQualifiedName = hirMethodCall.methodName;
		}
		if( ownerClassName.empty() == false && this->typeRegistry != nullptr &&
			argumentVariables.empty() == false ) {
			std::string staticCheckName = ownerClassName;
			size_t lastDotPosition = staticCheckName.rfind( '.' );
			if( lastDotPosition != std::string::npos ) {
				staticCheckName = staticCheckName.substr( lastDotPosition + 1 );
			}
			semantic::TypeSharedPointer ownerType = this->typeRegistry->lookupType( staticCheckName );
			if( ownerType == nullptr ) {
				ownerType = this->typeRegistry->lookupType( ownerClassName );
			}
			if( ownerType != nullptr && ( ownerType->kind == semantic::Type::Kind::Class ||
				ownerType->kind == semantic::Type::Kind::Struct ) ) {
				semantic::MethodInfo* methodInfo = nullptr;
				if( ownerType->kind == semantic::Type::Kind::Class ) {
					semantic::ClassType* classType = static_cast<semantic::ClassType*>( ownerType.get() );
					methodInfo = classType->findMethod( hirMethodCall.methodName );
				}
				else {
					semantic::StructType* structType = static_cast<semantic::StructType*>( ownerType.get() );
					methodInfo = structType->findMethod( hirMethodCall.methodName );
				}
				if( methodInfo != nullptr && methodInfo->isStatic ) {
					argumentVariables.erase( argumentVariables.begin() );
				}
			}
		}
		if( hirMethodCall.receiverObject != nullptr ) {
			semantic::TypeSharedPointer fieldReceiverType = hirMethodCall.receiverObject->resolvedType;
			if( fieldReceiverType == nullptr && this->currentFunction->variableDescriptorTable.count( receiverVariable ) > 0 ) {
				fieldReceiverType = this->currentFunction->variableDescriptorTable[receiverVariable].variableType;
			}
			if( fieldReceiverType != nullptr && fieldReceiverType->kind == semantic::Type::Kind::Optional ) {
				fieldReceiverType = std::static_pointer_cast<semantic::OptionalType>( fieldReceiverType )->inner;
			}
			semantic::FieldInfo* fieldInformation = nullptr;
			bool receiverHasMethod = false;
			if( fieldReceiverType != nullptr && fieldReceiverType->kind == semantic::Type::Kind::Class ) {
				semantic::ClassTypeSharedPointer fieldClassType = std::static_pointer_cast<semantic::ClassType>( fieldReceiverType );
				receiverHasMethod = ( fieldClassType->findMethod( hirMethodCall.methodName ) != nullptr );
				if( receiverHasMethod == false ) {
					fieldInformation = fieldClassType->findField( hirMethodCall.methodName );
					if( fieldInformation == nullptr ) {
						semantic::TypeSharedPointer inheritedBaseType = fieldClassType->baseClass;
						while( inheritedBaseType != nullptr && inheritedBaseType->kind == semantic::Type::Kind::Class &&
							fieldInformation == nullptr ) {
							semantic::ClassTypeSharedPointer inheritedBaseClass = std::static_pointer_cast<semantic::ClassType>( inheritedBaseType );
							fieldInformation = inheritedBaseClass->findField( hirMethodCall.methodName );
							inheritedBaseType = inheritedBaseClass->baseClass;
						}
					}
				}
			}
			else if( fieldReceiverType != nullptr && fieldReceiverType->kind == semantic::Type::Kind::Struct ) {
				semantic::StructTypeSharedPointer fieldStructType = std::static_pointer_cast<semantic::StructType>( fieldReceiverType );
				receiverHasMethod = ( fieldStructType->findMethod( hirMethodCall.methodName ) != nullptr );
				if( receiverHasMethod == false ) {
					fieldInformation = fieldStructType->findField( hirMethodCall.methodName );
				}
			}
			if( fieldInformation != nullptr && fieldInformation->type != nullptr &&
				( fieldInformation->type->kind == semantic::Type::Kind::Function ||
				  fieldInformation->type->kind == semantic::Type::Kind::Callable ) ) {
				int fieldLayoutIndex = fieldInformation->index;
				std::string receiverTypeName = fieldReceiverType->name;
				size_t receiverGenericPosition = receiverTypeName.find( '<' );
				if( receiverGenericPosition != std::string::npos ) {
					receiverTypeName = receiverTypeName.substr( 0, receiverGenericPosition );
				}
				std::unordered_map<std::string, TypeLayoutDescriptor>::const_iterator receiverLayoutIterator =
					this->currentModule->typeLayoutTable.find( receiverTypeName );
				if( receiverLayoutIterator != this->currentModule->typeLayoutTable.end() ) {
					const TypeLayoutDescriptor& receiverLayout = receiverLayoutIterator->second;
					for( size_t layoutFieldIndex = 0; layoutFieldIndex < receiverLayout.fieldNames.size(); layoutFieldIndex++ ) {
						if( receiverLayout.fieldNames[layoutFieldIndex] == hirMethodCall.methodName ) {
							fieldLayoutIndex = static_cast<int>( layoutFieldIndex );
							break;
						}
					}
				}
				MIRInstruction fieldAddressInstruction( MIRInstructionKind::ComputeFieldAddress );
				fieldAddressInstruction.sourceOperands.push_back( receiverVariable );
				fieldAddressInstruction.fieldAccessName = hirMethodCall.methodName;
				fieldAddressInstruction.fieldLayoutIndex = fieldLayoutIndex;
				fieldAddressInstruction.operandType = fieldInformation->type;
				fieldAddressInstruction.sourceLocation = hirMethodCall.sourceLocation;
				std::string calleeVariableName = fmt::format(
					"_field_callee_{}_{}", hirMethodCall.methodName,
					this->currentFunction->nextAvailableVariableIdentifier
				);
				MIRVariableIdentifier calleeVariable = this->currentFunction->allocateVariable(
					calleeVariableName, fieldInformation->type, false
				);
				fieldAddressInstruction.destinationVariable = calleeVariable;
				this->emitInstruction( fieldAddressInstruction );
				callInstruction.calledFunctionQualifiedName = calleeVariableName;
				argumentVariables.erase( argumentVariables.begin() );
			}
		}
		callInstruction.sourceOperands = std::move( argumentVariables );
		callInstruction.operandType = callResultType;
		callInstruction.sourceLocation = hirMethodCall.sourceLocation;
		for( const std::pair<std::string, hir::HIRNodeSharedPointer>& keywordArgument : hirMethodCall.keywordArguments ) {
			callInstruction.keywordArgumentKeys.push_back( keywordArgument.first );
			MIRVariableIdentifier valueVariable = this->lowerExpression( keywordArgument.second );
			callInstruction.keywordArgumentValues.push_back( valueVariable );
		}
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
			"_mcall", callResultType, false
		);
		callInstruction.destinationVariable = resultVariable;
		if( useInvoke ) {
			std::shared_ptr<MIRBasicBlock> continuationBlock = this->currentFunction->createBasicBlock( "invoke.cont" );
			callInstruction.trueBranchTarget = continuationBlock->blockIdentifier;
			callInstruction.landingPadTarget = this->activeLandingPad;
			this->emitTerminator( callInstruction );
			this->switchToBlock( continuationBlock );
			return resultVariable;
		}
		return this->emitInstruction( callInstruction );
	}
	
	MIRVariableIdentifier MIRLowering::lowerFieldAccess( hir::HIRFieldAccess& hirFieldAccess ) {
		
		if( hirFieldAccess.fieldName == semantic::qualname::fields::MetadataName ||
			hirFieldAccess.fieldName == semantic::qualname::fields::MetadataPackage ||
			hirFieldAccess.fieldName == semantic::qualname::fields::MetadataQualified ) {
			MIRVariableIdentifier objectVariable = this->lowerExpression( hirFieldAccess.objectExpression );
			MIRInstruction metadataInstruction( MIRInstructionKind::LoadMetadataField );
			metadataInstruction.sourceOperands.push_back( objectVariable );
			metadataInstruction.fieldAccessName = hirFieldAccess.fieldName;
			metadataInstruction.operandType = hirFieldAccess.resolvedType;
			metadataInstruction.sourceLocation = hirFieldAccess.sourceLocation;
			MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
				fmt::format( "_meta_{}", hirFieldAccess.fieldName ), hirFieldAccess.resolvedType, false
			);
			metadataInstruction.destinationVariable = resultVariable;
			return this->emitInstruction( metadataInstruction );
		}
		
		// Static field access is backed by a module-level global, not an instance slot.
		semantic::TypeSharedPointer fieldObjectType = hirFieldAccess.objectExpression != nullptr ? hirFieldAccess.objectExpression->resolvedType : nullptr;
		if( fieldObjectType == nullptr && hirFieldAccess.objectExpression != nullptr &&
			hirFieldAccess.objectExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
			hir::HIRIdentifier& fieldIdentifier = static_cast<hir::HIRIdentifier&>( *hirFieldAccess.objectExpression );
			if( this->typeRegistry != nullptr ) {
				semantic::TypeSharedPointer lookedUpType = this->typeRegistry->lookupType( fieldIdentifier.identifierName );
				if( lookedUpType == nullptr ) {
					for( const std::pair<const std::string, semantic::TypeSharedPointer>& typeEntry : this->typeRegistry->getUserTypes() ) {
						if( typeEntry.second != nullptr && typeEntry.second->name == fieldIdentifier.identifierName &&
							typeEntry.second->kind == semantic::Type::Kind::Class ) {
							lookedUpType = typeEntry.second;
							break;
						}
					}
				}
				if( lookedUpType != nullptr ) {
					fieldObjectType = lookedUpType;
				}
			}
		}
		if( fieldObjectType != nullptr && fieldObjectType->kind == semantic::Type::Kind::Class ) {
			semantic::ClassTypeSharedPointer fieldClassType = std::dynamic_pointer_cast<semantic::ClassType>( fieldObjectType );
			if( fieldClassType != nullptr ) {
				semantic::FieldInfo* staticFieldInfo = fieldClassType->findField( hirFieldAccess.fieldName );
				if( staticFieldInfo != nullptr && staticFieldInfo->isStatic ) {
					std::string globalName = fmt::format( "{}.{}", fieldClassType->qualified.empty() == false
						? fieldClassType->qualified : fieldClassType->name, hirFieldAccess.fieldName );
					MIRInstruction loadInstruction( MIRInstructionKind::LoadVariable );
					loadInstruction.calledFunctionQualifiedName = fmt::format( "@{}", globalName );
					loadInstruction.operandType = hirFieldAccess.resolvedType;
					loadInstruction.sourceLocation = hirFieldAccess.sourceLocation;
					MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable(
						fmt::format( "_static_{}", hirFieldAccess.fieldName ), hirFieldAccess.resolvedType, false
					);
					loadInstruction.destinationVariable = resultVariable;
					return this->emitInstruction( loadInstruction );
				}
			}
		}
		if( hirFieldAccess.objectExpression != nullptr &&
			hirFieldAccess.objectExpression->nodeKind == hir::HIRNodeKind::Identifier ) {
			hir::HIRIdentifier& idNode = static_cast<hir::HIRIdentifier&>( *hirFieldAccess.objectExpression );
			semantic::TypeSharedPointer enumTypeLookup = this->typeRegistry != nullptr
				? this->typeRegistry->lookupType( idNode.identifierName ) : nullptr;
			if( enumTypeLookup != nullptr && enumTypeLookup->kind == semantic::Type::Kind::Enum ) {
				hirFieldAccess.objectExpression->resolvedType = enumTypeLookup;
			}
		}
		if( hirFieldAccess.objectExpression != nullptr &&
			hirFieldAccess.objectExpression->resolvedType != nullptr &&
			hirFieldAccess.objectExpression->resolvedType->kind == semantic::Type::Kind::Enum ) {
			std::string enumName = hirFieldAccess.objectExpression->resolvedType->name;
			std::string constantKey = fmt::format( "{}.{}", enumName, hirFieldAccess.fieldName );
			std::unordered_map<std::string, MIRModuleConstant>::iterator constantLookup = this->currentModule->moduleConstants.find( constantKey );
			if( constantLookup != this->currentModule->moduleConstants.end() ) {
				MIRInstruction constantInstruction( MIRInstructionKind::ConstantInteger );
				constantInstruction.integerConstantValue = constantLookup->second.integerValue;
				constantInstruction.operandType = hirFieldAccess.resolvedType;
				constantInstruction.sourceLocation = hirFieldAccess.sourceLocation;
				MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( fmt::format( "_enum_{}_{}", enumName, hirFieldAccess.fieldName ), hirFieldAccess.resolvedType, false );
				constantInstruction.destinationVariable = resultVariable;
				return this->emitInstruction( constantInstruction );
			}
			semantic::EnumTypeSharedPointer enumType = std::dynamic_pointer_cast<semantic::EnumType>( hirFieldAccess.objectExpression->resolvedType );
			if( enumType != nullptr ) {
				semantic::EnumVariantInfo* variantInfo = enumType->findVariant( hirFieldAccess.fieldName );
				if( variantInfo != nullptr ) {
					int64_t variantValue = variantInfo->discriminant;
					MIRInstruction constantInstruction( MIRInstructionKind::ConstantInteger );
					constantInstruction.integerConstantValue = variantValue;
					constantInstruction.operandType = hirFieldAccess.resolvedType;
					constantInstruction.sourceLocation = hirFieldAccess.sourceLocation;
					MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( fmt::format( "_enum_{}_{}", enumName, hirFieldAccess.fieldName ), hirFieldAccess.resolvedType, false );
					constantInstruction.destinationVariable = resultVariable;
					return this->emitInstruction( constantInstruction );
				}
			}
		}
		MIRVariableIdentifier objectVariable = this->lowerExpression( hirFieldAccess.objectExpression );
		int resolvedFieldIndex = hirFieldAccess.fieldLayoutIndex;
		semantic::TypeSharedPointer objectType = hirFieldAccess.objectExpression != nullptr ? hirFieldAccess.objectExpression->resolvedType : nullptr;
		if( objectType == nullptr && this->currentFunction->variableDescriptorTable.count( objectVariable ) > 0 ) {
			objectType = this->currentFunction->variableDescriptorTable[objectVariable].variableType;
		}
		if( resolvedFieldIndex < 0 && objectType != nullptr ) {
			std::function<std::string( std::string )> stripGenericSuffix = []( std::string typeName ) -> std::string {
				size_t genericPosition = typeName.find( '<' );
				if( genericPosition != std::string::npos ) {
					typeName = typeName.substr( 0, genericPosition );
				}
				return typeName;
			};
			std::string objectQualifiedName = stripGenericSuffix(
				objectType->qualified.empty() == false ? objectType->qualified : objectType->name
			);
			std::string objectTypeName = stripGenericSuffix( objectType->name );
			const TypeLayoutDescriptor* fieldLayout = nullptr;
			std::unordered_map<std::string, TypeLayoutDescriptor>::const_iterator qualifiedLayout =
				this->currentModule->typeLayoutTable.find( objectQualifiedName );
			if( qualifiedLayout != this->currentModule->typeLayoutTable.end() ) {
				fieldLayout = &qualifiedLayout->second;
			}
			else if( objectTypeName != objectQualifiedName ) {
				std::unordered_map<std::string, TypeLayoutDescriptor>::const_iterator bareLayout =
					this->currentModule->typeLayoutTable.find( objectTypeName );
				if( bareLayout != this->currentModule->typeLayoutTable.end() ) {
					fieldLayout = &bareLayout->second;
				}
			}
			if( fieldLayout != nullptr ) {
				for( size_t fieldIndex = 0; fieldIndex < fieldLayout->fieldNames.size(); fieldIndex++ ) {
					if( fieldLayout->fieldNames[fieldIndex] == hirFieldAccess.fieldName ) {
						resolvedFieldIndex = static_cast<int>( fieldIndex );
						break;
					}
				}
			}
		}
		MIRInstruction gepInstruction( MIRInstructionKind::ComputeFieldAddress );
		gepInstruction.sourceOperands.push_back( objectVariable );
		gepInstruction.fieldAccessName = hirFieldAccess.fieldName;
		gepInstruction.fieldLayoutIndex = resolvedFieldIndex;
		gepInstruction.operandType = hirFieldAccess.resolvedType;
		gepInstruction.sourceLocation = hirFieldAccess.sourceLocation;
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( fmt::format( "_field_{}", hirFieldAccess.fieldName ), hirFieldAccess.resolvedType, false );
		gepInstruction.destinationVariable = resultVariable;
		return this->emitInstruction( gepInstruction );
	}
	
	MIRVariableIdentifier MIRLowering::lowerIndexAccess( hir::HIRIndexAccess& hirIndexAccess ) {
		MIRVariableIdentifier objectVariable = this->lowerExpression( hirIndexAccess.objectExpression );
		MIRVariableIdentifier indexVariable = this->lowerExpression( hirIndexAccess.indexExpression );
		semantic::TypeSharedPointer objectType = hirIndexAccess.objectExpression->resolvedType;
		if( objectType != nullptr &&
			( objectType->kind == semantic::Type::Kind::Class ||
			  objectType->kind == semantic::Type::Kind::Interface ) ) {
			std::string ownerClassName = objectType->name;
			size_t genericBracketPosition = ownerClassName.find( '<' );
			if( genericBracketPosition != std::string::npos ) {
				ownerClassName = ownerClassName.substr( 0, genericBracketPosition );
			}
			if( this->typeRegistry != nullptr ) {
				semantic::TypeSharedPointer resolvedOwnerType = this->typeRegistry->lookupType( ownerClassName );
				if( resolvedOwnerType != nullptr && resolvedOwnerType->qualified.empty() == false ) {
					ownerClassName = resolvedOwnerType->qualified;
					size_t genericPos = ownerClassName.find( '<' );
					if( genericPos != std::string::npos ) {
						ownerClassName = ownerClassName.substr( 0, genericPos );
					}
				}
			}
			bool useInvoke = ( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER );
			MIRInstruction callInstruction( useInvoke ? MIRInstructionKind::InvokeFunction : MIRInstructionKind::CallFunction );
			callInstruction.calledFunctionQualifiedName = ownerClassName + ".get";
			callInstruction.sourceOperands.push_back( objectVariable );
			callInstruction.sourceOperands.push_back( indexVariable );
			callInstruction.operandType = hirIndexAccess.resolvedType;
			callInstruction.sourceLocation = hirIndexAccess.sourceLocation;
			MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_index", hirIndexAccess.resolvedType, false );
			callInstruction.destinationVariable = resultVariable;
			if( useInvoke ) {
				std::shared_ptr<MIRBasicBlock> continuationBlock = this->currentFunction->createBasicBlock( "invoke.cont" );
				callInstruction.trueBranchTarget = continuationBlock->blockIdentifier;
				callInstruction.landingPadTarget = this->activeLandingPad;
				this->emitTerminator( callInstruction );
				this->switchToBlock( continuationBlock );
				return resultVariable;
			}
			return this->emitInstruction( callInstruction );
		}
		MIRInstruction gepInstruction( MIRInstructionKind::ComputeIndexAddress );
		gepInstruction.sourceOperands.push_back( objectVariable );
		gepInstruction.sourceOperands.push_back( indexVariable );
		gepInstruction.operandType = hirIndexAccess.resolvedType;
		gepInstruction.sourceLocation = hirIndexAccess.sourceLocation;
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_index", hirIndexAccess.resolvedType, false );
		gepInstruction.destinationVariable = resultVariable;
		return this->emitInstruction( gepInstruction );
	}
	
	MIRVariableIdentifier MIRLowering::lowerConstruct( hir::HIRConstruct& hirConstruct ) {
		std::vector<MIRVariableIdentifier> fieldVariables;
		for( const std::pair<std::string, hir::HIRNodeSharedPointer>& field : hirConstruct.constructorFields ) {
			fieldVariables.push_back( this->lowerExpression( field.second ) );
		}
		MIRInstruction constructInstruction( MIRInstructionKind::ConstructObject );
		constructInstruction.sourceOperands = std::move( fieldVariables );
		constructInstruction.operandType = hirConstruct.constructedType;
		constructInstruction.sourceLocation = hirConstruct.sourceLocation;
		if( this->activeLandingPad != INVALID_BLOCK_IDENTIFIER ) {
			constructInstruction.landingPadTarget = this->activeLandingPad;
		}
		if( hirConstruct.constructedType != nullptr ) {
			std::string constructedName = hirConstruct.constructedType->qualified.empty() == false
				? hirConstruct.constructedType->qualified
				: hirConstruct.constructedType->name;
			size_t genericBracketPosition = constructedName.find( '<' );
			if( genericBracketPosition != std::string::npos ) {
				constructedName = constructedName.substr( 0, genericBracketPosition );
			}
			constructInstruction.calledFunctionQualifiedName = constructedName;
		}
		MIRVariableIdentifier resultVariable = this->currentFunction->allocateVariable( "_construct", hirConstruct.constructedType, false );
		constructInstruction.destinationVariable = resultVariable;
		return this->emitInstruction( constructInstruction );
	}
	
	MIRVariableIdentifier MIRLowering::emitInstruction( MIRInstruction instruction ) {
		if( this->currentBlock == nullptr || this->currentBlock->isTerminated ) {
			return instruction.destinationVariable;
		}
		instruction.instructionIdentifier = this->nextInstructionIdentifier++;
		MIRVariableIdentifier destinationVariable = instruction.destinationVariable;
		this->currentBlock->blockInstructions.push_back( std::move( instruction ) );
		return destinationVariable;
	}
	
	void MIRLowering::emitTerminator( MIRInstruction terminator ) {
		if( this->currentBlock == nullptr || this->currentBlock->isTerminated ) {
			return;
		}
		terminator.instructionIdentifier = this->nextInstructionIdentifier++;
		this->currentBlock->blockInstructions.push_back( std::move( terminator ) );
		this->currentBlock->isTerminated = true;
	}
	
	void MIRLowering::switchToBlock( std::shared_ptr<MIRBasicBlock> targetBlock ) {
		this->currentBlock = std::move( targetBlock );
	}
	
	void MIRLowering::ensureBlockTerminated() {
		if( this->currentBlock != nullptr && this->currentBlock->isTerminated == false ) {
			this->emitDeferredStatements();
			MIRInstruction returnInstruction( MIRInstructionKind::ReturnValue );
			this->emitTerminator( returnInstruction );
		}
	}
	
} // namespace uranite::ir::mir
