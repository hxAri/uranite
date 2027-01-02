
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

#include <stdexcept>

#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include "uranite/ir/hir/lowering.hpp"
#include "uranite/semantic/qualnames.hpp"

namespace uranite::ir::hir {
	
	static std::string deriveModulePath( const std::string& pathname ) {
		size_t stdlibsPos = pathname.find( "stdlibs/" );
		if( stdlibsPos == std::string::npos ) {
			if( pathname.empty() ) {
				return "";
			}
			// Non-stdlib sources have no canonical package root available here, so
			// derive a stable module identity from the source path itself. This keeps
			// free-function symbols unique across user modules while matching the
			// identity used at call sites (both come from the same Source).
			std::string pathModule = "module";
			for( char pathChar : pathname ) {
				bool isIdentifierChar = ( pathChar >= 'a' && pathChar <= 'z' ) ||
					( pathChar >= 'A' && pathChar <= 'Z' ) ||
					( pathChar >= '0' && pathChar <= '9' ) ||
					pathChar == '_';
				pathModule += isIdentifierChar ? pathChar : '_';
			}
			return pathModule;
		}
		std::string relative = pathname.substr( stdlibsPos + 8 );
		size_t extPos = relative.rfind( ".urn" );
		if( extPos != std::string::npos ) {
			relative = relative.substr( 0, extPos );
		}
		std::string modulePath = std::string( semantic::qualname::modules::Uranite ) + ".";
		for( char c : relative ) {
			if( c == '/' ) {
				modulePath += '.';
			}
			else {
				modulePath += c;
			}
		}
		return modulePath;
	}
	
	HIRLowering::HIRLowering( semantic::Analyzer& semanticAnalyzer, diagnostic::Engine& diagnosticEngine )
		: semanticAnalyzer( semanticAnalyzer ),
		  diagnosticEngine( diagnosticEngine ) {
	}
	
	semantic::TypeSharedPointer HIRLowering::inferExpressionType( const ast::nodes::ExpressionSharedPointer& expression ) {
		if( expression == nullptr ) {
			return nullptr;
		}
		if( expression->semanticType != nullptr ) {
			return expression->semanticType;
		}
		if( expression->kind == ast::Node::Kind::RegexLiteral ) {
			semantic::TypeSharedPointer regexType = this->semanticAnalyzer.types().lookupType( semantic::qualname::classes::regexp::Qualified );
			if( regexType == nullptr ) {
				regexType = this->semanticAnalyzer.types().lookupType( semantic::qualname::classes::regexp::Name );
			}
			return regexType;
		}
		if( expression->kind == ast::Node::Kind::SelfExpression ) {
			if( this->currentOwnerClassName.empty() ) {
				return nullptr;
			}
			std::string baseName = this->currentOwnerClassName;
			size_t lastDot = baseName.rfind( '.' );
			if( lastDot != std::string::npos ) {
				baseName = baseName.substr( lastDot + 1 );
			}
			semantic::TypeSharedPointer ownerType = this->semanticAnalyzer.types().lookupType( baseName );
			if( ownerType == nullptr ) {
				ownerType = this->semanticAnalyzer.types().lookupType( this->currentOwnerClassName );
			}
			return ownerType;
		}
		if( expression->kind == ast::Node::Kind::MemberAccessExpression ) {
			ast::nodes::MemberAccessExpression& memberAccess = static_cast<ast::nodes::MemberAccessExpression&>( *expression );
			semantic::TypeSharedPointer objectType = this->inferExpressionType( memberAccess.object );
			if( objectType == nullptr ) {
				return nullptr;
			}
			std::string memberName = memberAccess.member;
			std::function<semantic::TypeSharedPointer( semantic::TypeSharedPointer )> lookupFieldType = [&]( semantic::TypeSharedPointer type ) -> semantic::TypeSharedPointer {
				if( type->kind == semantic::Type::Kind::Class ) {
					semantic::ClassTypeSharedPointer classType = std::static_pointer_cast<semantic::ClassType>( type );
					semantic::FieldInfo* fieldInfo = classType->findField( memberName );
					if( fieldInfo != nullptr ) {
						return fieldInfo->type;
					}
					semantic::MethodInfo* methodInfo = classType->findMethod( memberName );
					if( methodInfo == nullptr ) {
						std::string baseName = classType->name;
						size_t bracketPosition = baseName.find( '<' );
						if( bracketPosition != std::string::npos ) {
							baseName = baseName.substr( 0, bracketPosition );
						}
						semantic::TypeSharedPointer baseType = this->semanticAnalyzer.types().lookupType( baseName );
						if( baseType != nullptr && baseType->kind == semantic::Type::Kind::Class ) {
							methodInfo = std::static_pointer_cast<semantic::ClassType>( baseType )->findMethod( memberName );
						}
					}
					if( methodInfo != nullptr && methodInfo->isProperty && methodInfo->type != nullptr &&
						methodInfo->type->kind == semantic::Type::Kind::Function ) {
						return std::static_pointer_cast<semantic::FunctionType>( methodInfo->type )->returnType;
					}
				}
				return nullptr;
			};
			semantic::TypeSharedPointer resultType = lookupFieldType( objectType );
			if( resultType == nullptr ) {
				std::string baseName = objectType->name;
				size_t bracketPosition = baseName.find( '<' );
				if( bracketPosition != std::string::npos ) {
					baseName = baseName.substr( 0, bracketPosition );
				}
				semantic::TypeSharedPointer baseType = this->semanticAnalyzer.types().lookupType( baseName );
				if( baseType != nullptr && baseType.get() != objectType.get() ) {
					resultType = lookupFieldType( baseType );
				}
			}
			return resultType;
		}
		return nullptr;
	}
	
	semantic::TypeSharedPointer HIRLowering::resolveTypeNode( const ast::nodes::TypeNodeSharedPointer& typeNode ) {
		if( typeNode == nullptr ) {
			return nullptr;
		}
		return this->semanticAnalyzer.resolveTypeFromNode( typeNode );
	}

	semantic::TypeSharedPointer HIRLowering::resolveOwnerDeclarationType( semantic::Type::Kind expectedKind, const std::string& declarationName, const lookup::SourceSharedPointer& declarationSource, const void* declarationIdentity ) {
		semantic::TypeSharedPointer ownerType = this->semanticAnalyzer.resolveTypeForDeclaration(
			expectedKind, declarationName, declarationSource, declarationIdentity
		);
		if( ownerType == nullptr ) {
			ownerType = this->semanticAnalyzer.types().lookupType( declarationName );
		}
		return ownerType;
	}

	std::shared_ptr<HIRModule> HIRLowering::lower( ast::nodes::Program& programRoot ) {
		std::string moduleName = "";
		if( programRoot.module != nullptr ) {
			moduleName = programRoot.module->name;
		}
		std::shared_ptr<HIRModule> hirModule = std::make_shared<HIRModule>( moduleName, programRoot.source );
		for( const ast::nodes::DeclarationSharedPointer& declaration : programRoot.declarations ) {
			if( declaration == nullptr ) {
				continue;
			}
			switch( declaration->kind ) {
				case ast::Node::Kind::FunctionDeclaration: {
					ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *declaration );
					std::shared_ptr<HIRFunctionDefinition> hirFunction = this->lowerFunctionDeclaration( functionDeclaration );
					if( hirFunction != nullptr ) {
						for( const ast::nodes::DeclarationSharedPointer& nestedDeclaration : functionDeclaration.nestedFunctions ) {
							if( nestedDeclaration != nullptr && nestedDeclaration->kind == ast::Node::Kind::FunctionDeclaration ) {
								ast::nodes::FunctionDeclaration& nestedFunction =
									static_cast<ast::nodes::FunctionDeclaration&>( *nestedDeclaration );
								std::shared_ptr<HIRFunctionDefinition> hirNested = this->lowerFunctionDeclaration( nestedFunction );
								if( hirNested != nullptr ) {
									hirFunction->nestedFunctionDefinitions.push_back( std::move( hirNested ) );
								}
							}
						}
						hirModule->functionDefinitions.push_back( std::move( hirFunction ) );
					}
					break;
				}
				case ast::Node::Kind::ClassDeclaration: {
					ast::nodes::ClassDeclaration& classDeclaration = static_cast<ast::nodes::ClassDeclaration&>( *declaration );
					std::shared_ptr<HIRClassDefinition> hirClass = this->lowerClassDeclaration( classDeclaration );
					if( hirClass != nullptr ) {
						std::vector<std::shared_ptr<HIRClassDefinition>> pendingClassDefinitions;
						pendingClassDefinitions.push_back( hirClass );
						for( size_t pendingIndex = 0; pendingIndex < pendingClassDefinitions.size(); pendingIndex++ ) {
							std::shared_ptr<HIRClassDefinition> currentClassDefinition = pendingClassDefinitions[pendingIndex];
							hirModule->classDefinitions.push_back( currentClassDefinition );
							for( HIRNodeSharedPointer& nestedNode : currentClassDefinition->nestedDeclarations ) {
								if( nestedNode == nullptr ) {
									continue;
								}
								if( nestedNode->nodeKind == HIRNodeKind::ClassDefinition ) {
									pendingClassDefinitions.push_back( std::static_pointer_cast<HIRClassDefinition>( nestedNode ) );
								}
								else if( nestedNode->nodeKind == HIRNodeKind::StructDefinition ) {
									std::shared_ptr<HIRStructDefinition> nestedStructDefinition = std::static_pointer_cast<HIRStructDefinition>( nestedNode );
									std::vector<std::shared_ptr<HIRStructDefinition>> pendingStructDefinitions;
									pendingStructDefinitions.push_back( nestedStructDefinition );
									for( size_t structIndex = 0; structIndex < pendingStructDefinitions.size(); structIndex++ ) {
										std::shared_ptr<HIRStructDefinition> currentStructDefinition = pendingStructDefinitions[structIndex];
										hirModule->structDefinitions.push_back( currentStructDefinition );
										for( HIRNodeSharedPointer& structNestedNode : currentStructDefinition->nestedDeclarations ) {
											if( structNestedNode == nullptr ) {
												continue;
											}
											if( structNestedNode->nodeKind == HIRNodeKind::StructDefinition ) {
												pendingStructDefinitions.push_back( std::static_pointer_cast<HIRStructDefinition>( structNestedNode ) );
											}
											else if( structNestedNode->nodeKind == HIRNodeKind::ClassDefinition ) {
												pendingClassDefinitions.push_back( std::static_pointer_cast<HIRClassDefinition>( structNestedNode ) );
											}
											else if( structNestedNode->nodeKind == HIRNodeKind::EnumDefinition ) {
												hirModule->enumDefinitions.push_back( std::static_pointer_cast<HIREnumDefinition>( structNestedNode ) );
											}
											else if( structNestedNode->nodeKind == HIRNodeKind::InterfaceDefinition ) {
												hirModule->interfaceDefinitions.push_back( std::static_pointer_cast<HIRInterfaceDefinition>( structNestedNode ) );
											}
										}
									}
								}
								else if( nestedNode->nodeKind == HIRNodeKind::EnumDefinition ) {
									hirModule->enumDefinitions.push_back( std::static_pointer_cast<HIREnumDefinition>( nestedNode ) );
								}
								else if( nestedNode->nodeKind == HIRNodeKind::InterfaceDefinition ) {
									hirModule->interfaceDefinitions.push_back( std::static_pointer_cast<HIRInterfaceDefinition>( nestedNode ) );
								}
							}
						}
					}
					break;
				}
				case ast::Node::Kind::StructDeclaration: {
					ast::nodes::StructDeclaration& structDeclaration = static_cast<ast::nodes::StructDeclaration&>( *declaration );
					std::shared_ptr<HIRStructDefinition> hirStruct = this->lowerStructDefinition( structDeclaration );
					if( hirStruct != nullptr ) {
						std::vector<std::shared_ptr<HIRStructDefinition>> pendingStructDefinitions;
						pendingStructDefinitions.push_back( hirStruct );
						for( size_t structIndex = 0; structIndex < pendingStructDefinitions.size(); structIndex++ ) {
							std::shared_ptr<HIRStructDefinition> currentStructDefinition = pendingStructDefinitions[structIndex];
							hirModule->structDefinitions.push_back( currentStructDefinition );
							for( HIRNodeSharedPointer& structNestedNode : currentStructDefinition->nestedDeclarations ) {
								if( structNestedNode == nullptr ) {
									continue;
								}
								if( structNestedNode->nodeKind == HIRNodeKind::StructDefinition ) {
									pendingStructDefinitions.push_back( std::static_pointer_cast<HIRStructDefinition>( structNestedNode ) );
								}
								else if( structNestedNode->nodeKind == HIRNodeKind::ClassDefinition ) {
									std::shared_ptr<HIRClassDefinition> nestedClassDefinition = std::static_pointer_cast<HIRClassDefinition>( structNestedNode );
									std::vector<std::shared_ptr<HIRClassDefinition>> pendingClassDefinitions;
									pendingClassDefinitions.push_back( nestedClassDefinition );
									for( size_t classIndex = 0; classIndex < pendingClassDefinitions.size(); classIndex++ ) {
										std::shared_ptr<HIRClassDefinition> currentClassDefinition = pendingClassDefinitions[classIndex];
										hirModule->classDefinitions.push_back( currentClassDefinition );
										for( HIRNodeSharedPointer& nestedNode : currentClassDefinition->nestedDeclarations ) {
											if( nestedNode == nullptr ) {
												continue;
											}
											if( nestedNode->nodeKind == HIRNodeKind::ClassDefinition ) {
												pendingClassDefinitions.push_back( std::static_pointer_cast<HIRClassDefinition>( nestedNode ) );
											}
											else if( nestedNode->nodeKind == HIRNodeKind::StructDefinition ) {
												pendingStructDefinitions.push_back( std::static_pointer_cast<HIRStructDefinition>( nestedNode ) );
											}
											else if( nestedNode->nodeKind == HIRNodeKind::EnumDefinition ) {
												hirModule->enumDefinitions.push_back( std::static_pointer_cast<HIREnumDefinition>( nestedNode ) );
											}
											else if( nestedNode->nodeKind == HIRNodeKind::InterfaceDefinition ) {
												hirModule->interfaceDefinitions.push_back( std::static_pointer_cast<HIRInterfaceDefinition>( nestedNode ) );
											}
										}
									}
								}
								else if( structNestedNode->nodeKind == HIRNodeKind::EnumDefinition ) {
									hirModule->enumDefinitions.push_back( std::static_pointer_cast<HIREnumDefinition>( structNestedNode ) );
								}
								else if( structNestedNode->nodeKind == HIRNodeKind::InterfaceDefinition ) {
									hirModule->interfaceDefinitions.push_back( std::static_pointer_cast<HIRInterfaceDefinition>( structNestedNode ) );
								}
							}
						}
					}
					break;
				}
				case ast::Node::Kind::EnumDeclaration: {
					ast::nodes::EnumDeclaration& enumDeclaration = static_cast<ast::nodes::EnumDeclaration&>( *declaration );
					std::shared_ptr<HIREnumDefinition> hirEnum = this->lowerEnumDeclaration( enumDeclaration );
					if( hirEnum != nullptr ) {
						hirModule->enumDefinitions.push_back( std::move( hirEnum ) );
					}
					break;
				}
				case ast::Node::Kind::InterfaceDeclaration: {
					ast::nodes::InterfaceDeclaration& interfaceDeclaration = static_cast<ast::nodes::InterfaceDeclaration&>( *declaration );
					std::shared_ptr<HIRInterfaceDefinition> hirInterface = this->lowerInterfaceDeclaration( interfaceDeclaration );
					if( hirInterface != nullptr ) {
						hirModule->interfaceDefinitions.push_back( std::move( hirInterface ) );
					}
					break;
				}
				case ast::Node::Kind::ExternDeclaration: {
					ast::nodes::ExternDeclaration& externDeclaration = static_cast<ast::nodes::ExternDeclaration&>( *declaration );
					std::shared_ptr<HIRExternFunctionDeclaration> hirExtern = this->lowerExternDeclaration( externDeclaration );
					if( hirExtern != nullptr ) {
						hirModule->externFunctionDeclarations.push_back( std::move( hirExtern ) );
					}
					break;
				}
				case ast::Node::Kind::ConstantDeclaration: {
					ast::nodes::ConstantDeclaration& constantDeclaration = static_cast<ast::nodes::ConstantDeclaration&>( *declaration );
					std::shared_ptr<HIRGlobalVariableDefinition> hirGlobal = this->lowerConstantDeclaration( constantDeclaration );
					if( hirGlobal != nullptr ) {
						bool treatAsGlobalVariable = constantDeclaration.isGlobalVariable;
						if( treatAsGlobalVariable == false && constantDeclaration.initializer != nullptr ) {
							ast::Node::Kind initializerKind = constantDeclaration.initializer->kind;
							if( initializerKind != ast::Node::Kind::IntegerLiteral &&
								initializerKind != ast::Node::Kind::FloatLiteral &&
								initializerKind != ast::Node::Kind::BooleanLiteral &&
								initializerKind != ast::Node::Kind::StringLiteral &&
								initializerKind != ast::Node::Kind::NoneLiteral ) {
								treatAsGlobalVariable = true;
							}
						}
						if( treatAsGlobalVariable ) {
							hirModule->globalVariableDefinitions.push_back( std::move( hirGlobal ) );
						}
						else {
							std::shared_ptr<HIRConstantDefinition> hirConstant = std::make_shared<HIRConstantDefinition>(
								hirGlobal->variableName,
								hirGlobal->variableType,
								hirGlobal->initializerExpression,
								hirGlobal->sourceLocation
							);
							hirConstant->accessModifier = hirGlobal->accessModifier;
							hirModule->constantDefinitions.push_back( std::move( hirConstant ) );
						}
					}
					break;
				}
				default:
					break;
			}
		}
		return hirModule;
	}
	
	std::shared_ptr<HIRFunctionDefinition> HIRLowering::lowerFunctionDeclaration( ast::nodes::FunctionDeclaration& declaration ) {
		std::vector<std::pair<std::string, semantic::TypeSharedPointer>> savedGenericTypes;
		for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			semantic::TypeSharedPointer existing = this->semanticAnalyzer.types().lookupType( genericParameter->name );
			savedGenericTypes.emplace_back( genericParameter->name, existing );
			semantic::GenericParameterTypeSharedPointer genericParameterType = std::make_shared<semantic::GenericParameterType>( genericParameter->name );
			this->semanticAnalyzer.types().registerType( genericParameter->name, genericParameterType );
		}
		semantic::TypeSharedPointer returnType = this->resolveTypeNode( declaration.returnType );
		std::shared_ptr<HIRFunctionDefinition> hirFunction = std::make_shared<HIRFunctionDefinition>(
			declaration.name,
			returnType,
			declaration.source
		);
		hirFunction->accessModifier = declaration.access;
		hirFunction->isVirtualMethod = declaration.isVirtual;
		hirFunction->isStaticMethod = declaration.isStatic;
		hirFunction->isAsyncFunction = declaration.isAsync;
		hirFunction->isOverrideMethod = declaration.isOverride;
		hirFunction->isAbstractMethod = declaration.isAbstract;
		hirFunction->isFinalMethod = declaration.isFinal;
		hirFunction->isConstMethod = declaration.isConst;
		hirFunction->isGeneratorFunction = declaration.isGenerator;
		hirFunction->isNativeMethod = declaration.isNative;
		hirFunction->isNakedMethod = declaration.isNaked;
		hirFunction->isPropertyMethod = declaration.isProperty;
		if( declaration.source != nullptr && declaration.name != "main" ) {
			std::string modulePath = deriveModulePath( declaration.source->filename );
			if( modulePath.empty() == false ) {
				hirFunction->mangledName = fmt::format( "{}.{}", modulePath, declaration.name );
			}
		}
		for( const ast::nodes::FunctionParameterSharedPointer& parameter : declaration.parameters ) {
			if( parameter != nullptr ) {
				hirFunction->parameterDescriptors.push_back( this->lowerParameter( *parameter ) );
			}
		}
		for( const ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			if( genericParameter != nullptr ) {
				hirFunction->genericParameters.push_back( this->lowerGenericParameter( *genericParameter ) );
			}
		}
		semantic::TypeSharedPointer savedReturnType = this->currentReturnType;
		this->currentReturnType = returnType;
		if( declaration.body.empty() == false ) {
			hirFunction->functionBody = this->lowerStatementBlock( declaration.body, declaration.source );
		}
		this->currentReturnType = savedReturnType;
		for( const std::pair<std::string, semantic::TypeSharedPointer>& saved : savedGenericTypes ) {
			if( saved.second != nullptr ) {
				this->semanticAnalyzer.types().registerType( saved.first, saved.second );
			}
			else {
				this->semanticAnalyzer.types().unregisterType( saved.first );
			}
		}
		return hirFunction;
	}
	
	std::shared_ptr<HIRClassDefinition> HIRLowering::lowerClassDeclaration( ast::nodes::ClassDeclaration& declaration ) {
		std::vector<std::pair<std::string, semantic::TypeSharedPointer>> savedClassGenericTypes;
		for( ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			semantic::TypeSharedPointer existing = this->semanticAnalyzer.types().lookupType( genericParameter->name );
			savedClassGenericTypes.emplace_back( genericParameter->name, existing );
			semantic::GenericParameterTypeSharedPointer genericParameterType = std::make_shared<semantic::GenericParameterType>( genericParameter->name );
			this->semanticAnalyzer.types().registerType( genericParameter->name, genericParameterType );
		}
		std::shared_ptr<HIRClassDefinition> hirClass = std::make_shared<HIRClassDefinition>(
			declaration.name,
			declaration.source
		);
		hirClass->accessModifier = declaration.access;
		hirClass->isFinalClass = declaration.isFinal;
		hirClass->isAbstractClass = declaration.isAbstract;
		hirClass->isReadonlyClass = declaration.isReadonly;
		hirClass->isNativeClass = declaration.isNative;
		hirClass->usedTraitNames = declaration.usedTraits;
		if( declaration.baseClassType != nullptr &&
			declaration.baseClassType->kind == ast::Node::Kind::SimpleType ) {
			ast::nodes::SimpleTypeNode& baseType =
				static_cast<ast::nodes::SimpleTypeNode&>( *declaration.baseClassType );
			hirClass->parentClassQualifiedName = baseType.name;
			{
				semantic::TypeSharedPointer parentType = this->semanticAnalyzer.types().lookupType( baseType.name );
				if( parentType != nullptr && parentType->qualified.empty() == false ) {
					hirClass->parentClassQualifiedName = parentType->qualified;
				}
			}
		}
		int fieldIndex = 0;
		for( const ast::nodes::FieldDeclarationSharedPointer& field : declaration.fields ) {
			if( field != nullptr ) {
				hirClass->fieldDescriptors.push_back( this->lowerFieldDeclaration( *field, fieldIndex++ ) );
			}
		}
		
		// Promoted constructor fields: constructor parameters declared with a
		// visibility modifier promote to instance fields, appended after the
		// declared fields in constructor scan order (matching the semantic
		// analyzer's promoted field registration).
		for( const ast::nodes::DeclarationSharedPointer& method : declaration.methods ) {
			if( method == nullptr || method->kind != ast::Node::Kind::FunctionDeclaration ) {
				continue;
			}
			ast::nodes::FunctionDeclaration& constructorFunction = static_cast<ast::nodes::FunctionDeclaration&>( *method );
			if( constructorFunction.name != declaration.name ) {
				continue;
			}
			for( const ast::nodes::FunctionParameterSharedPointer& promotedParameter : constructorFunction.parameters ) {
				if( promotedParameter == nullptr || promotedParameter->isProperty == false || promotedParameter->type == nullptr ) {
					continue;
				}
				HIRFieldDescriptor promotedFieldDescriptor;
				promotedFieldDescriptor.fieldName = promotedParameter->name;
				promotedFieldDescriptor.fieldType = this->resolveTypeNode( promotedParameter->type );
				promotedFieldDescriptor.fieldIndex = fieldIndex++;
				promotedFieldDescriptor.fieldAccess = promotedParameter->propertyAccess;
				hirClass->fieldDescriptors.push_back( std::move( promotedFieldDescriptor ) );
			}
		}
		for( const ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			if( genericParameter != nullptr ) {
				hirClass->genericParameters.push_back( this->lowerGenericParameter( *genericParameter ) );
			}
		}
		semantic::TypeSharedPointer classType = this->resolveOwnerDeclarationType( semantic::Type::Kind::Class, declaration.name, declaration.source, &declaration );
		std::string classQualifiedName = ( classType != nullptr && classType->qualified.empty() == false )
			? classType->qualified : declaration.name;
		hirClass->classQualifiedName = classQualifiedName;
		for( const ast::nodes::TypeNodeSharedPointer& interfaceNode : declaration.interfaces ) {
			if( interfaceNode == nullptr ) {
				continue;
			}
			std::string interfaceName;
			if( interfaceNode->kind == ast::Node::Kind::SimpleType ) {
				interfaceName = static_cast<ast::nodes::SimpleTypeNode&>( *interfaceNode ).name;
			}
			else if( interfaceNode->kind == ast::Node::Kind::GenericType ) {
				interfaceName = static_cast<ast::nodes::GenericTypeNode&>( *interfaceNode ).name;
			}
			if( interfaceName.empty() == false ) {
				std::string interfaceQualified = interfaceName;
				semantic::TypeSharedPointer interfaceSemaType = this->semanticAnalyzer.types().lookupType( interfaceName );
				if( interfaceSemaType != nullptr && interfaceSemaType->qualified.empty() == false ) {
					interfaceQualified = interfaceSemaType->qualified;
				}
				hirClass->implementedInterfaceQualifiedNames.push_back( interfaceQualified );
			}
		}
		std::string previousOwnerClassName = this->currentOwnerClassName;
		this->currentOwnerClassName = classQualifiedName;
		for( const ast::nodes::DeclarationSharedPointer& method : declaration.methods ) {
			if( method != nullptr && method->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
				std::shared_ptr<HIRFunctionDefinition> hirMethod = this->lowerFunctionDeclaration( functionDeclaration );
				if( hirMethod != nullptr ) {
					hirMethod->ownerClassName = classQualifiedName;
					for( HIRParameterDescriptor& parameterDescriptor : hirMethod->parameterDescriptors ) {
						if( parameterDescriptor.isSelfParameter && parameterDescriptor.parameterType == nullptr ) {
							parameterDescriptor.parameterType = classType;
						}
					}
					hirClass->methodDefinitions.push_back( std::move( hirMethod ) );
				}
			}
		}
		this->currentOwnerClassName = previousOwnerClassName;
		for( const ast::nodes::DeclarationSharedPointer& nestedDeclaration : declaration.nestedDeclarations ) {
			if( nestedDeclaration == nullptr ) {
				continue;
			}
			if( nestedDeclaration->kind == ast::Node::Kind::ClassDeclaration ) {
				ast::nodes::ClassDeclaration& nestedClass = static_cast<ast::nodes::ClassDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIRClassDefinition> hirNestedClass = this->lowerClassDeclaration( nestedClass );
				if( hirNestedClass != nullptr ) {
					hirClass->nestedDeclarations.push_back( hirNestedClass );
				}
			}
			else if( nestedDeclaration->kind == ast::Node::Kind::StructDeclaration ) {
				ast::nodes::StructDeclaration& nestedStruct = static_cast<ast::nodes::StructDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIRStructDefinition> hirNestedStruct = this->lowerStructDefinition( nestedStruct );
				if( hirNestedStruct != nullptr ) {
					hirClass->nestedDeclarations.push_back( hirNestedStruct );
				}
			}
			else if( nestedDeclaration->kind == ast::Node::Kind::EnumDeclaration ) {
				ast::nodes::EnumDeclaration& nestedEnum = static_cast<ast::nodes::EnumDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIREnumDefinition> hirNestedEnum = this->lowerEnumDeclaration( nestedEnum );
				if( hirNestedEnum != nullptr ) {
					hirClass->nestedDeclarations.push_back( hirNestedEnum );
				}
			}
			else if( nestedDeclaration->kind == ast::Node::Kind::InterfaceDeclaration ) {
				ast::nodes::InterfaceDeclaration& nestedInterface = static_cast<ast::nodes::InterfaceDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIRInterfaceDefinition> hirNestedInterface = this->lowerInterfaceDeclaration( nestedInterface );
				if( hirNestedInterface != nullptr ) {
					hirClass->nestedDeclarations.push_back( hirNestedInterface );
				}
			}
		}
		for( const std::pair<std::string, semantic::TypeSharedPointer>& saved : savedClassGenericTypes ) {
			if( saved.second != nullptr ) {
				this->semanticAnalyzer.types().registerType( saved.first, saved.second );
			}
			else {
				this->semanticAnalyzer.types().unregisterType( saved.first );
			}
		}
		return hirClass;
	}
	
	std::shared_ptr<HIRStructDefinition> HIRLowering::lowerStructDefinition( ast::nodes::StructDeclaration& declaration ) {
		semantic::TypeSharedPointer structType = this->resolveOwnerDeclarationType( semantic::Type::Kind::Struct, declaration.name, declaration.source, &declaration );
		std::string structQualifiedName = ( structType != nullptr && structType->qualified.empty() == false )
			? structType->qualified : declaration.name;
		std::shared_ptr<HIRStructDefinition> hirStruct = std::make_shared<HIRStructDefinition>(
			declaration.name,
			declaration.source
		);
		hirStruct->accessModifier = declaration.access;
		hirStruct->usedTraitNames = declaration.usedTraits;
		hirStruct->structQualifiedName = structQualifiedName;
		int fieldIndex = 0;
		for( const ast::nodes::FieldDeclarationSharedPointer& field : declaration.fields ) {
			if( field != nullptr ) {
				hirStruct->fieldDescriptors.push_back( this->lowerFieldDeclaration( *field, fieldIndex++ ) );
			}
		}
		
		// Promoted constructor fields: constructor parameters declared with a
		// visibility modifier promote to instance fields, appended after the
		// declared fields in constructor scan order (matching the semantic
		// analyzer's promoted field registration).
		for( const ast::nodes::DeclarationSharedPointer& method : declaration.methods ) {
			if( method == nullptr || method->kind != ast::Node::Kind::FunctionDeclaration ) {
				continue;
			}
			ast::nodes::FunctionDeclaration& constructorFunction = static_cast<ast::nodes::FunctionDeclaration&>( *method );
			if( constructorFunction.name != declaration.name ) {
				continue;
			}
			for( const ast::nodes::FunctionParameterSharedPointer& promotedParameter : constructorFunction.parameters ) {
				if( promotedParameter == nullptr || promotedParameter->isProperty == false || promotedParameter->type == nullptr ) {
					continue;
				}
				HIRFieldDescriptor promotedFieldDescriptor;
				promotedFieldDescriptor.fieldName = promotedParameter->name;
				promotedFieldDescriptor.fieldType = this->resolveTypeNode( promotedParameter->type );
				promotedFieldDescriptor.fieldIndex = fieldIndex++;
				promotedFieldDescriptor.fieldAccess = promotedParameter->propertyAccess;
				hirStruct->fieldDescriptors.push_back( std::move( promotedFieldDescriptor ) );
			}
		}
		for( const ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			if( genericParameter != nullptr ) {
				hirStruct->genericParameters.push_back( this->lowerGenericParameter( *genericParameter ) );
			}
		}
		for( const ast::nodes::DeclarationSharedPointer& method : declaration.methods ) {
			if( method != nullptr && method->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
				std::shared_ptr<HIRFunctionDefinition> hirMethod = this->lowerFunctionDeclaration( functionDeclaration );
				if( hirMethod != nullptr ) {
					hirMethod->ownerClassName = structQualifiedName;
					for( HIRParameterDescriptor& parameterDescriptor : hirMethod->parameterDescriptors ) {
						if( parameterDescriptor.isSelfParameter && parameterDescriptor.parameterType == nullptr ) {
							parameterDescriptor.parameterType = structType;
						}
					}
					hirStruct->methodDefinitions.push_back( std::move( hirMethod ) );
				}
			}
		}
		for( const ast::nodes::DeclarationSharedPointer& nestedDeclaration : declaration.nestedDeclarations ) {
			if( nestedDeclaration == nullptr ) {
				continue;
			}
			if( nestedDeclaration->kind == ast::Node::Kind::ClassDeclaration ) {
				ast::nodes::ClassDeclaration& nestedClass = static_cast<ast::nodes::ClassDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIRClassDefinition> hirNestedClass = this->lowerClassDeclaration( nestedClass );
				if( hirNestedClass != nullptr ) {
					hirStruct->nestedDeclarations.push_back( hirNestedClass );
				}
			}
			else if( nestedDeclaration->kind == ast::Node::Kind::StructDeclaration ) {
				ast::nodes::StructDeclaration& nestedStruct = static_cast<ast::nodes::StructDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIRStructDefinition> hirNestedStruct = this->lowerStructDefinition( nestedStruct );
				if( hirNestedStruct != nullptr ) {
					hirStruct->nestedDeclarations.push_back( hirNestedStruct );
				}
			}
			else if( nestedDeclaration->kind == ast::Node::Kind::EnumDeclaration ) {
				ast::nodes::EnumDeclaration& nestedEnum = static_cast<ast::nodes::EnumDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIREnumDefinition> hirNestedEnum = this->lowerEnumDeclaration( nestedEnum );
				if( hirNestedEnum != nullptr ) {
					hirStruct->nestedDeclarations.push_back( hirNestedEnum );
				}
			}
			else if( nestedDeclaration->kind == ast::Node::Kind::InterfaceDeclaration ) {
				ast::nodes::InterfaceDeclaration& nestedInterface = static_cast<ast::nodes::InterfaceDeclaration&>( *nestedDeclaration );
				std::shared_ptr<HIRInterfaceDefinition> hirNestedInterface = this->lowerInterfaceDeclaration( nestedInterface );
				if( hirNestedInterface != nullptr ) {
					hirStruct->nestedDeclarations.push_back( hirNestedInterface );
				}
			}
		}
		return hirStruct;
	}
	
	std::shared_ptr<HIREnumDefinition> HIRLowering::lowerEnumDeclaration( ast::nodes::EnumDeclaration& declaration ) {
		std::shared_ptr<HIREnumDefinition> hirEnum = std::make_shared<HIREnumDefinition>(
			declaration.name,
			declaration.source
		);
		hirEnum->accessModifier = declaration.access;
		semantic::TypeSharedPointer enumType = this->resolveOwnerDeclarationType( semantic::Type::Kind::Enum, declaration.name, declaration.source, &declaration );
		std::string enumQualifiedName = ( enumType != nullptr && enumType->qualified.empty() == false )
			? enumType->qualified : declaration.name;
		hirEnum->enumQualifiedName = enumQualifiedName;
		for( const ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			if( genericParameter != nullptr ) {
				hirEnum->genericParameters.push_back( this->lowerGenericParameter( *genericParameter ) );
			}
		}
		for( const ast::nodes::EnumVariantSharedPointer& variant : declaration.variants ) {
			if( variant == nullptr ) {
				continue;
			}
			HIREnumVariantDescriptor variantDescriptor;
			variantDescriptor.variantName = variant->name;
			if( variant->backedValue != nullptr ) {
				variantDescriptor.backedValueExpression = this->lowerExpression( variant->backedValue );
			}
			if( variant->discriminant != nullptr ) {
				variantDescriptor.discriminantExpression = this->lowerExpression( variant->discriminant );
			}
			int variantFieldIndex = 0;
			for( const ast::nodes::FieldDeclarationSharedPointer& field : variant->fields ) {
				if( field != nullptr ) {
					variantDescriptor.variantFields.push_back( this->lowerFieldDeclaration( *field, variantFieldIndex++ ) );
				}
			}
			for( const ast::nodes::DeclarationSharedPointer& method : variant->methods ) {
				if( method != nullptr && method->kind == ast::Node::Kind::FunctionDeclaration ) {
					ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
					std::shared_ptr<HIRFunctionDefinition> hirMethod = this->lowerFunctionDeclaration( functionDeclaration );
					if( hirMethod != nullptr ) {
						variantDescriptor.variantMethods.push_back( std::move( hirMethod ) );
					}
				}
			}
			hirEnum->variantDescriptors.push_back( std::move( variantDescriptor ) );
		}
		for( const ast::nodes::DeclarationSharedPointer& method : declaration.methods ) {
			if( method != nullptr && method->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
				std::shared_ptr<HIRFunctionDefinition> hirMethod = this->lowerFunctionDeclaration( functionDeclaration );
				if( hirMethod != nullptr ) {
					hirMethod->ownerClassName = enumQualifiedName;
					hirEnum->methodDefinitions.push_back( std::move( hirMethod ) );
				}
			}
		}
		return hirEnum;
	}
	
	std::shared_ptr<HIRInterfaceDefinition> HIRLowering::lowerInterfaceDeclaration( ast::nodes::InterfaceDeclaration& declaration ) {
		std::shared_ptr<HIRInterfaceDefinition> hirInterface = std::make_shared<HIRInterfaceDefinition>(
			declaration.name,
			declaration.source
		);
		hirInterface->accessModifier = declaration.access;
		hirInterface->isFinalInterface = declaration.isFinal;
		semantic::TypeSharedPointer interfaceType = this->resolveOwnerDeclarationType( semantic::Type::Kind::Interface, declaration.name, declaration.source, &declaration );
		std::string interfaceQualifiedName = ( interfaceType != nullptr && interfaceType->qualified.empty() == false )
			? interfaceType->qualified : declaration.name;
		for( const ast::nodes::GenericParameterSharedPointer& genericParameter : declaration.genericParameters ) {
			if( genericParameter != nullptr ) {
				hirInterface->genericParameters.push_back( this->lowerGenericParameter( *genericParameter ) );
			}
		}
		for( const ast::nodes::DeclarationSharedPointer& method : declaration.methods ) {
			if( method != nullptr && method->kind == ast::Node::Kind::FunctionDeclaration ) {
				ast::nodes::FunctionDeclaration& functionDeclaration = static_cast<ast::nodes::FunctionDeclaration&>( *method );
				std::shared_ptr<HIRFunctionDefinition> hirMethod = this->lowerFunctionDeclaration( functionDeclaration );
				if( hirMethod != nullptr ) {
					hirMethod->ownerClassName = interfaceQualifiedName;
					hirInterface->methodDefinitions.push_back( std::move( hirMethod ) );
				}
			}
		}
		return hirInterface;
	}
	
	std::shared_ptr<HIRExternFunctionDeclaration> HIRLowering::lowerExternDeclaration( ast::nodes::ExternDeclaration& declaration ) {
		std::shared_ptr<HIRExternFunctionDeclaration> hirExtern = std::make_shared<HIRExternFunctionDeclaration>(
			declaration.name,
			declaration.linkName,
			declaration.source
		);
		hirExtern->accessModifier = declaration.access;
		hirExtern->isVariadicFunction = declaration.isVariadic;
		for( const ast::nodes::ExternParameter& parameter : declaration.parameters ) {
			HIRParameterDescriptor parameterDescriptor;
			parameterDescriptor.parameterName = parameter.name;
			parameterDescriptor.parameterType = this->resolveTypeNode( parameter.type );
			hirExtern->parameterDescriptors.push_back( std::move( parameterDescriptor ) );
		}
		hirExtern->returnTypeDescriptor = this->resolveTypeNode( declaration.returnType );
		return hirExtern;
	}
	
	std::shared_ptr<HIRGlobalVariableDefinition> HIRLowering::lowerConstantDeclaration( ast::nodes::ConstantDeclaration& declaration ) {
		semantic::TypeSharedPointer variableType = this->resolveTypeNode( declaration.type );
		HIRNodeSharedPointer initializerExpression = nullptr;
		if( declaration.initializer != nullptr ) {
			initializerExpression = this->lowerExpression( declaration.initializer );
		}
		std::shared_ptr<HIRGlobalVariableDefinition> hirGlobal = std::make_shared<HIRGlobalVariableDefinition>(
			declaration.name,
			variableType,
			initializerExpression,
			declaration.source
		);
		hirGlobal->accessModifier = declaration.access;
		hirGlobal->isGlobalVariable = declaration.isGlobalVariable;
		return hirGlobal;
	}
	
	std::shared_ptr<HIRBlock> HIRLowering::lowerStatementBlock(
		const std::vector<ast::nodes::StatementSharedPointer>& statements,
		const lookup::SourceSharedPointer& sourceLocation
	) {
		std::shared_ptr<HIRBlock> hirBlock = std::make_shared<HIRBlock>( sourceLocation );
		for( const ast::nodes::StatementSharedPointer& statement : statements ) {
			if( statement == nullptr ) {
				continue;
			}
			HIRNodeSharedPointer loweredStatement = this->lowerStatement( statement );
			if( loweredStatement != nullptr ) {
				hirBlock->blockStatements.push_back( std::move( loweredStatement ) );
			}
		}
		return hirBlock;
	}
	
	HIRNodeSharedPointer HIRLowering::lowerStatement( const ast::nodes::StatementSharedPointer& statement ) {
		if( statement == nullptr ) {
			return nullptr;
		}
		switch( statement->kind ) {
			case ast::Node::Kind::VariableStatement: {
				ast::nodes::VariableStatement& variableStatement = static_cast<ast::nodes::VariableStatement&>( *statement );
				semantic::TypeSharedPointer variableType = this->resolveTypeNode( variableStatement.type );
				HIRNodeSharedPointer initializerExpression = nullptr;
				if( variableStatement.initializer != nullptr ) {
					initializerExpression = this->lowerExpression( variableStatement.initializer );
					initializerExpression = this->coerceToExpectedType( initializerExpression, variableType );
				}
				else if( variableType && variableType->kind == semantic::Type::Kind::Optional ) {
					initializerExpression = std::make_shared<HIRNoneLiteral>( variableType, variableStatement.source );
				}
				std::shared_ptr<HIRVariableBinding> hirVariable = std::make_shared<HIRVariableBinding>(
					variableStatement.name,
					variableType,
					initializerExpression,
					variableStatement.source
				);
				hirVariable->isMutableBinding = variableStatement.isMutable;
				hirVariable->isConstantBinding = variableStatement.isConstant;
				if( variableStatement.ownershipAnnotation.has_value() ) {
					hirVariable->isHeapAllocated = variableStatement.ownershipAnnotation->isHeapAllocated;
				}
				return hirVariable;
			}
			case ast::Node::Kind::AssignmentStatement: {
				ast::nodes::AssignStatement& assignStatement = static_cast<ast::nodes::AssignStatement&>( *statement );
				HIRNodeSharedPointer targetExpression = this->lowerExpression( assignStatement.target );
				HIRNodeSharedPointer valueExpression = this->lowerExpression( assignStatement.value );
				if( assignStatement.operation == token::Type::Assignment && targetExpression != nullptr ) {
					if( targetExpression->nodeKind == HIRNodeKind::IndexAccess ) {
						HIRIndexAccess& indexAccess = static_cast<HIRIndexAccess&>( *targetExpression );
						indexAccess.indexExpression = this->coerceContainerKeyType( indexAccess.objectExpression, indexAccess.indexExpression );
						semantic::TypeSharedPointer containerType = indexAccess.objectExpression != nullptr
							? indexAccess.objectExpression->resolvedType : nullptr;
						if( this->isIndexableContainer( containerType ) ) {
							valueExpression = this->coerceToExpectedType( valueExpression, indexAccess.resolvedType );
							std::vector<HIRNodeSharedPointer> setterArguments;
							setterArguments.push_back( indexAccess.indexExpression );
							setterArguments.push_back( valueExpression );
							std::shared_ptr<HIRMethodCall> setterCall = std::make_shared<HIRMethodCall>(
								indexAccess.objectExpression,
								semantic::qualname::interfaces::indexable::methods::Set,
								std::move( setterArguments ),
								this->semanticAnalyzer.types().getVoid(),
								assignStatement.source
							);
							return std::make_shared<HIRExpressionStatement>( std::move( setterCall ), assignStatement.source );
						}
					}
					valueExpression = this->coerceToExpectedType( valueExpression, targetExpression->resolvedType );
				}
				return std::make_shared<HIRAssignment>(
					assignStatement.operation,
					std::move( targetExpression ),
					std::move( valueExpression ),
					assignStatement.source
				);
			}
			case ast::Node::Kind::ReturnStatement: {
				ast::nodes::ReturnStatement& returnStatement = static_cast<ast::nodes::ReturnStatement&>( *statement );
				HIRNodeSharedPointer returnValue = nullptr;
				if( returnStatement.value != nullptr ) {
					returnValue = this->lowerExpression( returnStatement.value );
					if( this->currentReturnType != nullptr ) {
						returnValue = this->coerceToExpectedType( returnValue, this->currentReturnType );
					}
				}
				return std::make_shared<HIRReturn>( std::move( returnValue ), returnStatement.source );
			}
			case ast::Node::Kind::IfStatement: {
				ast::nodes::IfStatement& ifStatement = static_cast<ast::nodes::IfStatement&>( *statement );
				return this->desugarIfStatement( ifStatement );
			}
			case ast::Node::Kind::ForStatement: {
				ast::nodes::ForStatement& forStatement = static_cast<ast::nodes::ForStatement&>( *statement );
				return this->desugarForStatement( forStatement );
			}
			case ast::Node::Kind::WhileStatement: {
				ast::nodes::WhileStatement& whileStatement = static_cast<ast::nodes::WhileStatement&>( *statement );
				return this->desugarWhileStatement( whileStatement );
			}
			case ast::Node::Kind::BreakStatement: {
				return std::make_shared<HIRBreak>( statement->source );
			}
			case ast::Node::Kind::ContinueStatement: {
				return std::make_shared<HIRContinue>( statement->source );
			}
			case ast::Node::Kind::DeferStatement: {
				ast::nodes::DeferStatement& deferStatement = static_cast<ast::nodes::DeferStatement&>( *statement );
				HIRNodeSharedPointer deferredBody = this->lowerStatement( deferStatement.body );
				return std::make_shared<HIRDefer>( std::move( deferredBody ), deferStatement.source );
			}
			case ast::Node::Kind::DeleteStatement: {
				ast::nodes::DeleteStatement& deleteStatement = static_cast<ast::nodes::DeleteStatement&>( *statement );
				HIRNodeSharedPointer targetExpression = this->lowerExpression( deleteStatement.expression );
				return std::make_shared<HIRDelete>( std::move( targetExpression ), deleteStatement.source );
			}
			case ast::Node::Kind::ThrowStatement: {
				ast::nodes::ThrowStatement& throwStatement = static_cast<ast::nodes::ThrowStatement&>( *statement );
				HIRNodeSharedPointer thrownExpression = this->lowerExpression( throwStatement.expression );
				return std::make_shared<HIRThrow>( std::move( thrownExpression ), throwStatement.source );
			}
			case ast::Node::Kind::TryCatchStatement: {
				ast::nodes::TryCatchStatement& tryCatchStatement = static_cast<ast::nodes::TryCatchStatement&>( *statement );
				std::shared_ptr<HIRTryCatch> hirTryCatch = std::make_shared<HIRTryCatch>( tryCatchStatement.source );
				hirTryCatch->tryBody = this->lowerStatementBlock( tryCatchStatement.tryBody, tryCatchStatement.source );
				for( const ast::nodes::ExceptionClause& clause : tryCatchStatement.exceptionClauses ) {
					HIRExceptionHandler handler;
					handler.exceptionVariableName = clause.variableName;
					handler.sourceLocation = clause.source;
					for( const ast::nodes::TypeNodeSharedPointer& exceptionType : clause.exceptionTypes ) {
						semantic::TypeSharedPointer resolvedExceptionType = this->resolveTypeNode( exceptionType );
						if( resolvedExceptionType != nullptr ) {
							handler.exceptionTypes.push_back( resolvedExceptionType );
						}
					}
					handler.handlerBody = this->lowerStatementBlock( clause.body, clause.source );
					hirTryCatch->exceptionHandlers.push_back( std::move( handler ) );
				}
				if( tryCatchStatement.finallyBody.empty() == false ) {
					hirTryCatch->finallyBody = this->lowerStatementBlock( tryCatchStatement.finallyBody, tryCatchStatement.source );
				}
				return hirTryCatch;
			}
			case ast::Node::Kind::MatchStatement: {
				ast::nodes::MatchStatement& matchStatement = static_cast<ast::nodes::MatchStatement&>( *statement );
				HIRNodeSharedPointer matchSubject = this->lowerExpression( matchStatement.subject );
				std::vector<HIRMatchArm> matchArms;
				for( const ast::nodes::MatchArmNodeSharedPointer& arm : matchStatement.arms ) {
					if( arm == nullptr ) {
						continue;
					}
					HIRMatchArm hirArm;
					hirArm.armPattern = this->lowerExpression( arm->pattern );
					if( arm->guard != nullptr ) {
						hirArm.armGuard = this->lowerExpression( arm->guard );
					}
					hirArm.armBody = this->lowerStatementBlock( arm->body, arm->source );
					matchArms.push_back( std::move( hirArm ) );
				}
				return std::make_shared<HIRMatch>( std::move( matchSubject ), std::move( matchArms ), matchStatement.source );
			}
			case ast::Node::Kind::SwitchStatement: {
				ast::nodes::SwitchStatement& switchStatement = static_cast<ast::nodes::SwitchStatement&>( *statement );
				HIRNodeSharedPointer switchSubject = this->lowerExpression( switchStatement.subject );
				std::vector<HIRSwitchCase> switchCases;
				for( const ast::nodes::SwitchCaseNodeSharedPointer& caseNode : switchStatement.cases ) {
					if( caseNode == nullptr ) {
						continue;
					}
					HIRSwitchCase hirCase;
					hirCase.isDefaultCase = caseNode->isDefault;
					if( caseNode->pattern != nullptr ) {
						hirCase.casePattern = this->lowerExpression( caseNode->pattern );
					}
					hirCase.caseBody = this->lowerStatementBlock( caseNode->body, caseNode->source );
					switchCases.push_back( std::move( hirCase ) );
				}
				return std::make_shared<HIRSwitch>( std::move( switchSubject ), std::move( switchCases ), switchStatement.source );
			}
			case ast::Node::Kind::InlineAssemblyStatement: {
				ast::nodes::InlineAssemblyStatement& asmStatement = static_cast<ast::nodes::InlineAssemblyStatement&>( *statement );
				std::shared_ptr<HIRInlineAssembly> hirAsm = std::make_shared<HIRInlineAssembly>( asmStatement.source );
				hirAsm->isVolatile = asmStatement.isVolatile;
				if( asmStatement.archVariants.empty() == false ) {
					llvm::Triple triple( llvm::sys::getDefaultTargetTriple() );
					std::string targetArch;
					switch( triple.getArch() ) {
						case llvm::Triple::x86_64:
							targetArch = "x86-64";
							break;
						case llvm::Triple::aarch64:
						case llvm::Triple::aarch64_be:
							targetArch = "aarch64";
							break;
						case llvm::Triple::riscv64:
							targetArch = "riscv64";
							break;
						case llvm::Triple::arm:
						case llvm::Triple::armeb:
							targetArch = "arm";
							break;
						default:
							targetArch = triple.getArchName().str();
							break;
					}
					for( const ast::nodes::InlineAssemblyArchVariant& variant : asmStatement.archVariants ) {
						if( variant.targetArch == targetArch ) {
							hirAsm->assemblyTemplate = variant.asmTemplate;
							hirAsm->clobberRegisters = variant.clobbers;
							for( const ast::nodes::InlineAssemblyOperand& output : variant.outputs ) {
								HIRAsmOperand hirOperand;
								hirOperand.constraintString = output.constraint;
								hirOperand.boundExpression = this->lowerExpression( output.expression );
								hirAsm->outputOperands.push_back( std::move( hirOperand ) );
							}
							for( const ast::nodes::InlineAssemblyOperand& input : variant.inputs ) {
								HIRAsmOperand hirOperand;
								hirOperand.constraintString = input.constraint;
								hirOperand.boundExpression = this->lowerExpression( input.expression );
								hirAsm->inputOperands.push_back( std::move( hirOperand ) );
							}
							return hirAsm;
						}
					}
					return hirAsm;
				}
				hirAsm->assemblyTemplate = asmStatement.asmTemplate;
				hirAsm->clobberRegisters = asmStatement.clobbers;
				for( const ast::nodes::InlineAssemblyOperand& output : asmStatement.outputs ) {
					HIRAsmOperand hirOperand;
					hirOperand.constraintString = output.constraint;
					hirOperand.boundExpression = this->lowerExpression( output.expression );
					hirAsm->outputOperands.push_back( std::move( hirOperand ) );
				}
				for( const ast::nodes::InlineAssemblyOperand& input : asmStatement.inputs ) {
					HIRAsmOperand hirOperand;
					hirOperand.constraintString = input.constraint;
					hirOperand.boundExpression = this->lowerExpression( input.expression );
					hirAsm->inputOperands.push_back( std::move( hirOperand ) );
				}
				return hirAsm;
			}
			case ast::Node::Kind::UnsafeBlock: {
				ast::nodes::UnsafeBlockStatement& unsafeBlock = static_cast<ast::nodes::UnsafeBlockStatement&>( *statement );
				std::shared_ptr<HIRBlock> unsafeBody = this->lowerStatementBlock( unsafeBlock.body, unsafeBlock.source );
				return std::make_shared<HIRUnsafeBlock>( std::move( unsafeBody ), unsafeBlock.source );
			}
			case ast::Node::Kind::ExpressionStatement: {
				ast::nodes::ExpressionStatement& expressionStatement = static_cast<ast::nodes::ExpressionStatement&>( *statement );
				HIRNodeSharedPointer expression = this->lowerExpression( expressionStatement.expression );
				return std::make_shared<HIRExpressionStatement>( std::move( expression ), expressionStatement.source );
			}
			case ast::Node::Kind::PassStatement: {
				return std::make_shared<HIRPass>( statement->source );
			}
			case ast::Node::Kind::BlockStatement: {
				ast::nodes::BlockStatement& blockStatement = static_cast<ast::nodes::BlockStatement&>( *statement );
				return this->lowerStatementBlock( blockStatement.statements, blockStatement.source );
			}
			default:
				return nullptr;
		}
	}
	
	semantic::TypeSharedPointer HIRLowering::instantiateType( const semantic::TypeSharedPointer& type, const std::unordered_map<std::string, semantic::TypeSharedPointer>& substitutionMap ) {
		if( type == nullptr ) {
			return nullptr;
		}
		if( substitutionMap.empty() ) {
			return type;
		}
		return this->semanticAnalyzer.substituteGenerics( type, substitutionMap );
	}
	
	std::unordered_map<std::string, semantic::TypeSharedPointer> HIRLowering::typeSubstitutionMap( const semantic::TypeSharedPointer& type ) const {
		std::unordered_map<std::string, semantic::TypeSharedPointer> substitutionMap;
		if( type == nullptr ) {
			return substitutionMap;
		}
		if( type->kind == semantic::Type::Kind::Class ) {
			semantic::ClassTypeSharedPointer classType = std::dynamic_pointer_cast<semantic::ClassType>( type );
			if( classType == nullptr ) {
				return substitutionMap;
			}
			for( const std::pair<const std::string, semantic::TypeSharedPointer>& substitution : classType->typeSubstitutions ) {
				substitutionMap[substitution.first] = substitution.second;
			}
		}
		else if( type->kind == semantic::Type::Kind::Struct ) {
			semantic::StructTypeSharedPointer structType = std::dynamic_pointer_cast<semantic::StructType>( type );
			if( structType == nullptr ) {
				return substitutionMap;
			}
			for( const std::pair<const std::string, semantic::TypeSharedPointer>& substitution : structType->typeSubstitutions ) {
				substitutionMap[substitution.first] = substitution.second;
			}
		}
		return substitutionMap;
	}
	
	int32_t HIRLowering::findUnionVariantIndex( const semantic::TypeSharedPointer& unionType, const semantic::TypeSharedPointer& valueType ) const {
		if( unionType == nullptr || unionType->kind != semantic::Type::Kind::Union || valueType == nullptr ) {
			return -1;
		}
		semantic::UnionTypeSharedPointer unionTypePointer = std::static_pointer_cast<semantic::UnionType>( unionType );
		std::string valueName = valueType->name;
		size_t valueGenericPosition = valueName.find( '<' );
		if( valueGenericPosition != std::string::npos ) {
			valueName = valueName.substr( 0, valueGenericPosition );
		}
		std::string valueQualified = valueType->qualified.empty() == false ? valueType->qualified : valueType->name;
		size_t valueQualifiedGeneric = valueQualified.find( '<' );
		if( valueQualifiedGeneric != std::string::npos ) {
			valueQualified = valueQualified.substr( 0, valueQualifiedGeneric );
		}
		for( size_t index = 0; index < unionTypePointer->types.size(); index++ ) {
			const semantic::TypeSharedPointer& memberType = unionTypePointer->types[index];
			if( memberType == nullptr ) {
				continue;
			}
			std::string memberName = memberType->name;
			size_t memberGenericPosition = memberName.find( '<' );
			if( memberGenericPosition != std::string::npos ) {
				memberName = memberName.substr( 0, memberGenericPosition );
			}
			std::string memberQualified = memberType->qualified.empty() == false ? memberType->qualified : memberType->name;
			size_t memberQualifiedGeneric = memberQualified.find( '<' );
			if( memberQualifiedGeneric != std::string::npos ) {
				memberQualified = memberQualified.substr( 0, memberQualifiedGeneric );
			}
			if( memberType->kind == valueType->kind ) {
				if( memberQualified.empty() == false && valueQualified.empty() == false && memberQualified == valueQualified ) {
					return static_cast<int32_t>( index );
				}
				if( memberName.empty() == false && memberName == valueName ) {
					return static_cast<int32_t>( index );
				}
			}
			if( memberType->kind == semantic::Type::Kind::Callable && valueType->kind == semantic::Type::Kind::Function &&
				std::static_pointer_cast<semantic::FunctionType>( valueType )->isExtern == false ) {
				return static_cast<int32_t>( index );
			}
			if( memberType->kind == semantic::Type::Kind::Class && valueType->kind == semantic::Type::Kind::Class ) {
				if( memberName == valueName || ( memberQualified.empty() == false && memberQualified == valueQualified ) ) {
					return static_cast<int32_t>( index );
				}
			}
			if( ( memberType->kind == semantic::Type::Kind::Integer && valueType->kind == semantic::Type::Kind::Class ) ||
				( memberType->kind == semantic::Type::Kind::Class && valueType->kind == semantic::Type::Kind::Integer ) ) {
				if( memberName == valueName ) {
					return static_cast<int32_t>( index );
				}
			}
			if( ( memberType->kind == semantic::Type::Kind::String && valueType->kind == semantic::Type::Kind::Class && valueName == memberName ) ||
				( memberType->kind == semantic::Type::Kind::Class && valueType->kind == semantic::Type::Kind::String && valueName == memberName ) ) {
				return static_cast<int32_t>( index );
			}
		}
		return -1;
	}
	
	HIRNodeSharedPointer HIRLowering::coerceToExpectedType( HIRNodeSharedPointer expression, const semantic::TypeSharedPointer& expectedType ) {
		if( expression == nullptr || expectedType == nullptr ) {
			return expression;
		}
		semantic::TypeSharedPointer sourceType = expression->resolvedType;
		if( sourceType == nullptr ) {
			return expression;
		}
		if( expression->nodeKind == HIRNodeKind::MatchExpression ) {
			bool matchTargetsUnion = ( expectedType->kind == semantic::Type::Kind::Union );
			if( expectedType->kind == semantic::Type::Kind::Optional ) {
				semantic::OptionalTypeSharedPointer optionalMatchType = std::static_pointer_cast<semantic::OptionalType>( expectedType );
				matchTargetsUnion = ( optionalMatchType->inner != nullptr && optionalMatchType->inner->kind == semantic::Type::Kind::Union );
			}
			if( matchTargetsUnion ) {
				return this->coerceMatchExpression( expression, expectedType );
			}
		}
		if( expression->nodeKind == HIRNodeKind::TupleLiteral && expectedType->kind == semantic::Type::Kind::Tuple ) {
			semantic::TupleTypeSharedPointer expectedTupleType = std::static_pointer_cast<semantic::TupleType>( expectedType );
			HIRTupleLiteral& tupleLiteral = static_cast<HIRTupleLiteral&>( *expression );
			for( size_t index = 0; index < tupleLiteral.elementExpressions.size() && index < expectedTupleType->elements.size(); index++ ) {
				if( tupleLiteral.elementExpressions[index] != nullptr && expectedTupleType->elements[index] != nullptr ) {
					tupleLiteral.elementExpressions[index] = this->coerceToExpectedType( tupleLiteral.elementExpressions[index], expectedTupleType->elements[index] );
				}
			}
			return expression;
		}
		if( expectedType->kind == semantic::Type::Kind::Class && expression->nodeKind == HIRNodeKind::MapLiteral ) {
			semantic::ClassTypeSharedPointer expectedClassType = std::dynamic_pointer_cast<semantic::ClassType>( expectedType );
			if( expectedClassType == nullptr ) {
				return expression;
			}
			semantic::TypeSharedPointer keyExpectedType = nullptr;
			semantic::TypeSharedPointer valueExpectedType = nullptr;
			std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator keySub = expectedClassType->typeSubstitutions.find( "K" );
			if( keySub != expectedClassType->typeSubstitutions.end() ) {
				keyExpectedType = keySub->second;
			}
			std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator valueSub = expectedClassType->typeSubstitutions.find( "V" );
			if( valueSub != expectedClassType->typeSubstitutions.end() ) {
				valueExpectedType = valueSub->second;
			}
			if( keyExpectedType != nullptr || valueExpectedType != nullptr ) {
				HIRMapLiteral& mapLiteral = static_cast<HIRMapLiteral&>( *expression );
				for( std::pair<HIRNodeSharedPointer, HIRNodeSharedPointer>& entry : mapLiteral.entries ) {
					if( keyExpectedType != nullptr && entry.first != nullptr ) {
						entry.first = this->coerceToExpectedType( entry.first, keyExpectedType );
					}
					if( valueExpectedType != nullptr && entry.second != nullptr ) {
						entry.second = this->coerceToExpectedType( entry.second, valueExpectedType );
					}
				}
			}
			return expression;
		}
		if( expectedType->kind == semantic::Type::Kind::Class && expression->nodeKind == HIRNodeKind::ArrayLiteral ) {
			semantic::ClassTypeSharedPointer expectedClassType = std::dynamic_pointer_cast<semantic::ClassType>( expectedType );
			if( expectedClassType == nullptr ) {
				return expression;
			}
			semantic::TypeSharedPointer elementExpectedType = nullptr;
			std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator valueSub = expectedClassType->typeSubstitutions.find( "V" );
			if( valueSub != expectedClassType->typeSubstitutions.end() ) {
				elementExpectedType = valueSub->second;
			}
			else {
				std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator tSub = expectedClassType->typeSubstitutions.find( "T" );
				if( tSub != expectedClassType->typeSubstitutions.end() ) {
					elementExpectedType = tSub->second;
				}
				else {
					std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator eSub = expectedClassType->typeSubstitutions.find( "E" );
					if( eSub != expectedClassType->typeSubstitutions.end() ) {
						elementExpectedType = eSub->second;
					}
				}
			}
			if( elementExpectedType != nullptr ) {
				HIRArrayLiteral& arrayLiteral = static_cast<HIRArrayLiteral&>( *expression );
				for( size_t index = 0; index < arrayLiteral.elementExpressions.size(); index++ ) {
					if( arrayLiteral.elementExpressions[index] != nullptr ) {
						arrayLiteral.elementExpressions[index] = this->coerceToExpectedType( arrayLiteral.elementExpressions[index], elementExpectedType );
					}
				}
			}
			return expression;
		}
		if( expectedType->kind == semantic::Type::Kind::Class && expression->nodeKind == HIRNodeKind::TupleLiteral ) {
			semantic::ClassTypeSharedPointer expectedClassType = std::dynamic_pointer_cast<semantic::ClassType>( expectedType );
			if( expectedClassType == nullptr ) {
				return expression;
			}
			semantic::TypeSharedPointer tupleElementExpectedType = nullptr;
			if( expectedClassType->genericParameters.empty() == false && expectedClassType->genericParameters[0] != nullptr ) {
				std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator elementSubstitution =
					expectedClassType->typeSubstitutions.find( expectedClassType->genericParameters[0]->name );
				if( elementSubstitution != expectedClassType->typeSubstitutions.end() ) {
					tupleElementExpectedType = elementSubstitution->second;
				}
			}
			if( tupleElementExpectedType == nullptr ) {
				std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator elementSubstitution = expectedClassType->typeSubstitutions.find( "E" );
				if( elementSubstitution != expectedClassType->typeSubstitutions.end() ) {
					tupleElementExpectedType = elementSubstitution->second;
				}
			}
			if( tupleElementExpectedType != nullptr ) {
				HIRTupleLiteral& tupleLiteral = static_cast<HIRTupleLiteral&>( *expression );
				for( size_t index = 0; index < tupleLiteral.elementExpressions.size(); index++ ) {
					if( tupleLiteral.elementExpressions[index] != nullptr ) {
						tupleLiteral.elementExpressions[index] = this->coerceToExpectedType( tupleLiteral.elementExpressions[index], tupleElementExpectedType );
					}
				}
			}
			return expression;
		}
		if( expectedType->kind == semantic::Type::Kind::Union ) {
			if( sourceType->kind == semantic::Type::Kind::Union ) {
				semantic::UnionTypeSharedPointer sourceUnion = std::static_pointer_cast<semantic::UnionType>( sourceType );
				semantic::UnionTypeSharedPointer targetUnion = std::static_pointer_cast<semantic::UnionType>( expectedType );
				if( sourceUnion->types.size() == targetUnion->types.size() ) {
					bool same = true;
					for( size_t index = 0; index < sourceUnion->types.size(); index++ ) {
						if( sourceUnion->types[index] == nullptr || targetUnion->types[index] == nullptr ) {
							same = false;
							break;
						}
						if( sourceUnion->types[index]->toString() != targetUnion->types[index]->toString() ) {
							same = false;
							break;
						}
					}
					if( same ) {
						return expression;
					}
				}
				return std::make_shared<HIRBoxUnion>( expression, sourceType, expectedType, -1, expression->sourceLocation );
			}
			int32_t variantIndex = this->findUnionVariantIndex( expectedType, sourceType );
			if( variantIndex < 0 ) {
				semantic::UnionTypeSharedPointer unionTypePointer = std::static_pointer_cast<semantic::UnionType>( expectedType );
				for( size_t index = 0; index < unionTypePointer->types.size(); index++ ) {
					const semantic::TypeSharedPointer& memberType = unionTypePointer->types[index];
					if( memberType == nullptr ) {
						continue;
					}
					if( sourceType->kind == semantic::Type::Kind::Class && memberType->kind == semantic::Type::Kind::Class ) {
						variantIndex = static_cast<int32_t>( index );
						break;
					}
				}
			}
			if( variantIndex < 0 ) {
				return expression;
			}
			return std::make_shared<HIRBoxUnion>( expression, sourceType, expectedType, variantIndex, expression->sourceLocation );
		}
		if( expectedType->kind == semantic::Type::Kind::Optional ) {
			semantic::OptionalTypeSharedPointer optionalType = std::static_pointer_cast<semantic::OptionalType>( expectedType );
			if( optionalType->inner != nullptr && optionalType->inner->kind == semantic::Type::Kind::Union ) {
				if( sourceType->kind == semantic::Type::Kind::None ) {
					return expression;
				}
				if( sourceType->kind == semantic::Type::Kind::Optional ) {
					return expression;
				}
				HIRNodeSharedPointer boxedUnion = this->coerceToExpectedType( expression, optionalType->inner );
				return boxedUnion;
			}
		}
		return expression;
	}
	
	HIRNodeSharedPointer HIRLowering::coerceMatchExpression( HIRNodeSharedPointer expression, const semantic::TypeSharedPointer& expectedType ) {
		if( expression == nullptr || expression->nodeKind != HIRNodeKind::MatchExpression || expectedType == nullptr ) {
			return expression;
		}
		semantic::TypeSharedPointer branchTargetType = expectedType;
		if( expectedType->kind == semantic::Type::Kind::Optional ) {
			branchTargetType = std::static_pointer_cast<semantic::OptionalType>( expectedType )->inner;
		}
		if( branchTargetType == nullptr || branchTargetType->kind != semantic::Type::Kind::Union ) {
			return expression;
		}
		HIRMatchExpression& matchExpression = static_cast<HIRMatchExpression&>( *expression );
		for( size_t index = 0; index < matchExpression.matchValues.size(); index++ ) {
			if( matchExpression.matchValues[index] != nullptr ) {
				matchExpression.matchValues[index] = this->coerceToExpectedType( matchExpression.matchValues[index], branchTargetType );
			}
		}
		if( matchExpression.matchDefaultValue != nullptr ) {
			matchExpression.matchDefaultValue = this->coerceToExpectedType( matchExpression.matchDefaultValue, branchTargetType );
		}
		matchExpression.resolvedType = expectedType;
		return expression;
	}
	
	HIRNodeSharedPointer HIRLowering::coerceContainerKeyType( HIRNodeSharedPointer containerExpression, HIRNodeSharedPointer indexExpression ) {
		if( containerExpression == nullptr || indexExpression == nullptr ) {
			return indexExpression;
		}
		semantic::TypeSharedPointer containerType = containerExpression->resolvedType;
		if( containerType == nullptr ) {
			return indexExpression;
		}
		semantic::TypeSharedPointer resolvedContainerType = containerType;
		if( resolvedContainerType->kind == semantic::Type::Kind::Optional ) {
			resolvedContainerType = std::static_pointer_cast<semantic::OptionalType>( resolvedContainerType )->inner;
		}
		if( resolvedContainerType == nullptr || resolvedContainerType->kind != semantic::Type::Kind::Class ) {
			return indexExpression;
		}
		semantic::ClassTypeSharedPointer containerClassType = std::static_pointer_cast<semantic::ClassType>( resolvedContainerType );
		semantic::TypeSharedPointer keyType = nullptr;
		if( containerClassType->genericParameters.empty() == false && containerClassType->genericParameters[0] != nullptr ) {
			std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator keySubstitution =
				containerClassType->typeSubstitutions.find( containerClassType->genericParameters[0]->name );
			if( keySubstitution != containerClassType->typeSubstitutions.end() ) {
				keyType = keySubstitution->second;
			}
		}
		if( keyType == nullptr ) {
			std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator keySubstitution = containerClassType->typeSubstitutions.find( "K" );
			if( keySubstitution != containerClassType->typeSubstitutions.end() ) {
				keyType = keySubstitution->second;
			}
		}
		if( keyType == nullptr ) {
			return indexExpression;
		}
		return this->coerceToExpectedType( indexExpression, keyType );
	}
	
	bool HIRLowering::isIndexableContainer( const semantic::TypeSharedPointer& containerType ) const {
		if( containerType == nullptr ) {
			return false;
		}
		semantic::TypeSharedPointer resolvedContainerType = containerType;
		if( resolvedContainerType->kind == semantic::Type::Kind::Optional ) {
			resolvedContainerType = std::static_pointer_cast<semantic::OptionalType>( resolvedContainerType )->inner;
		}
		if( resolvedContainerType == nullptr ) {
			return false;
		}
		if( resolvedContainerType->kind == semantic::Type::Kind::Class ) {
			semantic::ClassTypeSharedPointer containerClassType = std::dynamic_pointer_cast<semantic::ClassType>( resolvedContainerType );
			if( containerClassType == nullptr ) {
				return false;
			}
			if( containerClassType->implementsInterface( semantic::qualname::Indexable ) ) {
				return true;
			}
			if( containerClassType->qualified.rfind( semantic::qualname::Indexable, 0 ) == 0 ||
				containerClassType->name.rfind( semantic::qualname::interfaces::indexable::Name, 0 ) == 0 ) {
				return true;
			}
			return containerClassType->findMethod( semantic::qualname::interfaces::indexable::methods::Set ) != nullptr;
		}
		if( resolvedContainerType->kind == semantic::Type::Kind::Interface ) {
			semantic::InterfaceTypeSharedPointer containerInterfaceType = std::dynamic_pointer_cast<semantic::InterfaceType>( resolvedContainerType );
			if( containerInterfaceType == nullptr ) {
				return false;
			}
			if( containerInterfaceType->extendsInterface( semantic::qualname::Indexable ) ) {
				return true;
			}
			return containerInterfaceType->findMethod( semantic::qualname::interfaces::indexable::methods::Set ) != nullptr;
		}
		return false;
	}
	
	HIRNodeSharedPointer HIRLowering::lowerExpression( const ast::nodes::ExpressionSharedPointer& expression ) {
		if( expression == nullptr ) {
			return nullptr;
		}
		switch( expression->kind ) {
			case ast::Node::Kind::IntegerLiteral: {
				ast::nodes::IntegerLiteralExpression& integerLiteral = static_cast<ast::nodes::IntegerLiteralExpression&>( *expression );
				return std::make_shared<HIRIntegerLiteral>(
					integerLiteral.value,
					integerLiteral.raw,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::FloatLiteral: {
				ast::nodes::FloatLiteralExpression& floatLiteral = static_cast<ast::nodes::FloatLiteralExpression&>( *expression );
				return std::make_shared<HIRFloatLiteral>(
					floatLiteral.value,
					floatLiteral.rawRepresentation,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::BooleanLiteral: {
				ast::nodes::BoolLiteralExpression& boolLiteral = static_cast<ast::nodes::BoolLiteralExpression&>( *expression );
				return std::make_shared<HIRBooleanLiteral>(
					boolLiteral.value,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::StringLiteral: {
				ast::nodes::StringLiteralExpression& stringLiteral = static_cast<ast::nodes::StringLiteralExpression&>( *expression );
				return std::make_shared<HIRStringLiteral>(
					stringLiteral.value,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::RegexLiteral: {
				ast::nodes::RegexLiteralExpression& regexLiteral = static_cast<ast::nodes::RegexLiteralExpression&>( *expression );
				semantic::TypeSharedPointer regexType = expression->semanticType;
				if( regexType == nullptr || regexType->kind == semantic::Type::Kind::Error ) {
					regexType = this->semanticAnalyzer.types().lookupType( semantic::qualname::classes::regexp::Qualified );
					if( regexType == nullptr ) {
						regexType = this->semanticAnalyzer.types().lookupType( semantic::qualname::classes::regexp::Name );
					}
				}
				return std::make_shared<HIRRegexLiteral>(
					regexLiteral.pattern,
					regexLiteral.flags,
					regexType,
					expression->source
				);
			}
			case ast::Node::Kind::CharLiteral: {
				ast::nodes::CharLiteralExpression& charLiteral = static_cast<ast::nodes::CharLiteralExpression&>( *expression );
				return std::make_shared<HIRCharLiteral>(
					charLiteral.value,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::NoneLiteral: {
				return std::make_shared<HIRNoneLiteral>( expression->semanticType, expression->source );
			}
			case ast::Node::Kind::IdentifierExpression: {
				ast::nodes::IdentifierExpression& identifierExpression = static_cast<ast::nodes::IdentifierExpression&>( *expression );
				std::shared_ptr<HIRIdentifier> hirIdentifier = std::make_shared<HIRIdentifier>(
					identifierExpression.name,
					expression->semanticType,
					expression->source
				);
				if( identifierExpression.resolvedSymbol != nullptr &&
					identifierExpression.resolvedSymbol->kind == semantic::Symbol::Kind::Function &&
					identifierExpression.resolvedSymbol->source != nullptr ) {
					std::string modulePath = deriveModulePath( identifierExpression.resolvedSymbol->source->filename );
					if( modulePath.empty() == false ) {
						hirIdentifier->qualifiedScopeName = fmt::format( "{}.{}", modulePath, identifierExpression.resolvedSymbol->name );
					}
				}
				return hirIdentifier;
			}
			case ast::Node::Kind::SelfExpression: {
				return std::make_shared<HIRSelfReference>( expression->semanticType, expression->source );
			}
			case ast::Node::Kind::ParentExpression: {
				return std::make_shared<HIRParentReference>( expression->semanticType, expression->source );
			}
			case ast::Node::Kind::BinaryExpression: {
				ast::nodes::BinaryExpression& binaryExpression = static_cast<ast::nodes::BinaryExpression&>( *expression );
				HIRNodeSharedPointer leftOperand = this->lowerExpression( binaryExpression.left );
				HIRNodeSharedPointer rightOperand = this->lowerExpression( binaryExpression.right );
				return std::make_shared<HIRBinaryOperation>(
					binaryExpression.operation,
					std::move( leftOperand ),
					std::move( rightOperand ),
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::UnaryExpression: {
				ast::nodes::UnaryExpression& unaryExpression = static_cast<ast::nodes::UnaryExpression&>( *expression );
				if( unaryExpression.operation == token::Type::KeywordMove ) {
					HIRNodeSharedPointer operand = this->lowerExpression( unaryExpression.operand );
					return std::make_shared<HIRMoveTransfer>( std::move( operand ), expression->semanticType, expression->source );
				}
				if( unaryExpression.operation == token::Type::KeywordAddressof ) {
					HIRNodeSharedPointer operand = this->lowerExpression( unaryExpression.operand );
					return std::make_shared<HIRAddressOf>( std::move( operand ), expression->semanticType, expression->source );
				}
				if( unaryExpression.operation == token::Type::Ampersand ) {
					HIRNodeSharedPointer operand = this->lowerExpression( unaryExpression.operand );
					return std::make_shared<HIRReference>( std::move( operand ), expression->semanticType, expression->source );
				}
				if( unaryExpression.operation == token::Type::Star && unaryExpression.isPrefix ) {
					HIRNodeSharedPointer operand = this->lowerExpression( unaryExpression.operand );
					return std::make_shared<HIRDereference>( std::move( operand ), expression->semanticType, expression->source );
				}
				HIRNodeSharedPointer operand = this->lowerExpression( unaryExpression.operand );
				return std::make_shared<HIRUnaryOperation>(
					unaryExpression.operation,
					std::move( operand ),
					unaryExpression.isPrefix,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::CallExpression: {
				ast::nodes::CallExpression& callExpression = static_cast<ast::nodes::CallExpression&>( *expression );
				HIRNodeSharedPointer calleeExpression = this->lowerExpression( callExpression.callee );
				semantic::TypeSharedPointer calleeType = callExpression.callee != nullptr ? callExpression.callee->semanticType : nullptr;
				if( calleeType == nullptr ) {
					calleeType = this->inferExpressionType( callExpression.callee );
				}
				std::unordered_map<std::string, semantic::TypeSharedPointer> callSubstitutionMap;
				semantic::FunctionTypeSharedPointer callFunctionType = nullptr;
				if( calleeType != nullptr && calleeType->kind == semantic::Type::Kind::Function ) {
					callFunctionType = std::static_pointer_cast<semantic::FunctionType>( calleeType );
					if( callExpression.typeArguments.empty() == false ) {
						for( size_t genericIndex = 0; genericIndex < callFunctionType->genericParameterNames.size() && genericIndex < callExpression.typeArguments.size(); genericIndex++ ) {
							semantic::TypeSharedPointer resolvedTypeArgument = this->resolveTypeNode( callExpression.typeArguments[genericIndex] );
							if( resolvedTypeArgument != nullptr ) {
								callSubstitutionMap[callFunctionType->genericParameterNames[genericIndex]] = resolvedTypeArgument;
							}
						}
					}
				}
				std::vector<semantic::TypeSharedPointer> positionalParameterTypes;
				if( calleeType != nullptr && calleeType->kind == semantic::Type::Kind::Function && callFunctionType != nullptr ) {
					for( const semantic::TypeSharedPointer& parameterType : callFunctionType->parameterTypes ) {
						positionalParameterTypes.push_back( this->instantiateType( parameterType, callSubstitutionMap ) );
					}
				}
				else if( calleeType != nullptr && calleeType->kind == semantic::Type::Kind::Callable ) {
					semantic::CallableTypeSharedPointer callableType = std::static_pointer_cast<semantic::CallableType>( calleeType );
					for( const semantic::TypeSharedPointer& parameterType : callableType->parameterTypes ) {
						positionalParameterTypes.push_back( parameterType );
					}
				}
				semantic::TypeSharedPointer variadicElementType = nullptr;
				if( callFunctionType != nullptr && callFunctionType->variadicElementType != nullptr ) {
					variadicElementType = this->instantiateType( callFunctionType->variadicElementType, callSubstitutionMap );
				}
				std::vector<HIRNodeSharedPointer> callArguments;
				for( size_t argumentIndex = 0; argumentIndex < callExpression.arguments.size(); argumentIndex++ ) {
					HIRNodeSharedPointer loweredArgument = this->lowerExpression( callExpression.arguments[argumentIndex] );
					semantic::TypeSharedPointer expectedParameterType = nullptr;
					if( argumentIndex < positionalParameterTypes.size() ) {
						expectedParameterType = positionalParameterTypes[argumentIndex];
					}
					else if( variadicElementType != nullptr ) {
						expectedParameterType = variadicElementType;
					}
					if( expectedParameterType != nullptr ) {
						loweredArgument = this->coerceToExpectedType( loweredArgument, expectedParameterType );
					}
					callArguments.push_back( loweredArgument );
				}
				std::shared_ptr<HIRFunctionCall> hirCall = std::make_shared<HIRFunctionCall>(
					std::move( calleeExpression ),
					std::move( callArguments ),
					expression->semanticType,
					expression->source
				);
				for( const ast::nodes::KeywordArgument& keywordArgument : callExpression.keywordArguments ) {
					HIRNodeSharedPointer loweredKeywordValue = this->lowerExpression( keywordArgument.value );
					semantic::TypeSharedPointer keywordExpectedType = nullptr;
					if( callFunctionType != nullptr ) {
						for( size_t parameterIndex = 0; parameterIndex < callFunctionType->parameterNames.size(); parameterIndex++ ) {
							if( callFunctionType->parameterNames[parameterIndex] == keywordArgument.name && parameterIndex < callFunctionType->parameterTypes.size() ) {
								keywordExpectedType = this->instantiateType( callFunctionType->parameterTypes[parameterIndex], callSubstitutionMap );
								break;
							}
						}
						if( keywordExpectedType == nullptr ) {
							for( size_t parameterIndex = 0; parameterIndex < callFunctionType->keywordOnlyParamNames.size(); parameterIndex++ ) {
								if( callFunctionType->keywordOnlyParamNames[parameterIndex] == keywordArgument.name && parameterIndex < callFunctionType->keywordOnlyParamTypes.size() ) {
									keywordExpectedType = this->instantiateType( callFunctionType->keywordOnlyParamTypes[parameterIndex], callSubstitutionMap );
									break;
								}
							}
						}
					}
					if( keywordExpectedType != nullptr ) {
						loweredKeywordValue = this->coerceToExpectedType( loweredKeywordValue, keywordExpectedType );
					}
					hirCall->keywordArguments.push_back( { keywordArgument.name, loweredKeywordValue } );
				}
				return hirCall;
			}
			case ast::Node::Kind::MethodCallExpression: {
				ast::nodes::MethodCallExpression& methodCallExpression = static_cast<ast::nodes::MethodCallExpression&>( *expression );
				HIRNodeSharedPointer receiverObject = this->lowerExpression( methodCallExpression.object );
				semantic::TypeSharedPointer receiverType = methodCallExpression.object != nullptr ? methodCallExpression.object->semanticType : nullptr;
				if( receiverType == nullptr ) {
					receiverType = this->inferExpressionType( methodCallExpression.object );
				}
				semantic::TypeSharedPointer resolvedReceiverType = receiverType;
				if( resolvedReceiverType != nullptr && resolvedReceiverType->kind == semantic::Type::Kind::Optional ) {
					resolvedReceiverType = std::static_pointer_cast<semantic::OptionalType>( resolvedReceiverType )->inner;
				}
				std::unordered_map<std::string, semantic::TypeSharedPointer> methodSubstitutionMap = this->typeSubstitutionMap( resolvedReceiverType );
				semantic::FunctionTypeSharedPointer methodFunctionType = nullptr;
				semantic::SymbolSharedPointer methodSymbol = methodCallExpression.resolvedMemberSymbol != nullptr
					? methodCallExpression.resolvedMemberSymbol : methodCallExpression.resolvedSymbol;
				if( methodSymbol != nullptr && methodSymbol->typeref != nullptr && methodSymbol->typeref->kind == semantic::Type::Kind::Function ) {
					methodFunctionType = std::static_pointer_cast<semantic::FunctionType>( methodSymbol->typeref );
					for( size_t genericIndex = 0; genericIndex < methodFunctionType->genericParameterNames.size() && genericIndex < methodCallExpression.typeArguments.size(); genericIndex++ ) {
						semantic::TypeSharedPointer resolvedTypeArgument = this->resolveTypeNode( methodCallExpression.typeArguments[genericIndex] );
						if( resolvedTypeArgument != nullptr ) {
							methodSubstitutionMap[methodFunctionType->genericParameterNames[genericIndex]] = resolvedTypeArgument;
						}
					}
				}
				std::vector<semantic::TypeSharedPointer> positionalParameterTypes;
				semantic::TypeSharedPointer variadicElementType = nullptr;
				if( methodFunctionType != nullptr ) {
					for( const semantic::TypeSharedPointer& parameterType : methodFunctionType->parameterTypes ) {
						positionalParameterTypes.push_back( this->instantiateType( parameterType, methodSubstitutionMap ) );
					}
					if( methodFunctionType->variadicElementType != nullptr ) {
						variadicElementType = this->instantiateType( methodFunctionType->variadicElementType, methodSubstitutionMap );
					}
				}
				std::vector<HIRNodeSharedPointer> callArguments;
				for( size_t argumentIndex = 0; argumentIndex < methodCallExpression.arguments.size(); argumentIndex++ ) {
					HIRNodeSharedPointer loweredArgument = this->lowerExpression( methodCallExpression.arguments[argumentIndex] );
					semantic::TypeSharedPointer expectedParameterType = nullptr;
					if( argumentIndex < positionalParameterTypes.size() ) {
						expectedParameterType = positionalParameterTypes[argumentIndex];
					}
					else if( variadicElementType != nullptr ) {
						expectedParameterType = variadicElementType;
					}
					if( expectedParameterType != nullptr ) {
						loweredArgument = this->coerceToExpectedType( loweredArgument, expectedParameterType );
					}
					callArguments.push_back( loweredArgument );
				}
				std::shared_ptr<HIRMethodCall> hirMethodCall = std::make_shared<HIRMethodCall>(
					std::move( receiverObject ),
					methodCallExpression.method,
					std::move( callArguments ),
					expression->semanticType,
					expression->source
				);
				for( const ast::nodes::KeywordArgument& keywordArgument : methodCallExpression.keywordArguments ) {
					HIRNodeSharedPointer loweredKeywordValue = this->lowerExpression( keywordArgument.value );
					semantic::TypeSharedPointer keywordExpectedType = nullptr;
					if( methodFunctionType != nullptr ) {
						for( size_t parameterIndex = 0; parameterIndex < methodFunctionType->parameterNames.size(); parameterIndex++ ) {
							if( methodFunctionType->parameterNames[parameterIndex] == keywordArgument.name && parameterIndex < methodFunctionType->parameterTypes.size() ) {
								keywordExpectedType = this->instantiateType( methodFunctionType->parameterTypes[parameterIndex], methodSubstitutionMap );
								break;
							}
						}
					}
					if( keywordExpectedType != nullptr ) {
						loweredKeywordValue = this->coerceToExpectedType( loweredKeywordValue, keywordExpectedType );
					}
					hirMethodCall->keywordArguments.push_back( { keywordArgument.name, loweredKeywordValue } );
				}
				return hirMethodCall;
			}
			case ast::Node::Kind::MemberAccessExpression: {
				ast::nodes::MemberAccessExpression& memberAccess = static_cast<ast::nodes::MemberAccessExpression&>( *expression );
				if( memberAccess.isMethodReference ) {
					HIRNodeSharedPointer receiverExpression = nullptr;
					if( memberAccess.methodReferenceIsStatic == false ) {
						receiverExpression = this->lowerExpression( memberAccess.object );
					}
					semantic::TypeSharedPointer methodSignature = nullptr;
					if( memberAccess.resolvedMemberSymbol != nullptr ) {
						methodSignature = memberAccess.resolvedMemberSymbol->typeref;
					}
					return std::make_shared<HIRMethodReference>(
						std::move( receiverExpression ),
						memberAccess.methodReferenceOwnerQualifiedName,
						memberAccess.member,
						memberAccess.methodReferenceIsStatic,
						std::move( methodSignature ),
						expression->semanticType,
						expression->source
					);
				}
				if( memberAccess.builtinMetadataValue.has_value() ) {
					if( memberAccess.object->kind != ast::Node::Kind::SelfExpression &&
						memberAccess.object->kind != ast::Node::Kind::ParentExpression &&
						memberAccess.object->kind != ast::Node::Kind::IdentifierExpression ) {
						this->lowerExpression( memberAccess.object );
					}
					semantic::TypeSharedPointer stringType = this->semanticAnalyzer.types().lookupType( semantic::qualname::classes::string::Name );
					if( stringType == nullptr ) {
						stringType = this->semanticAnalyzer.types().getString();
					}
					return std::make_shared<HIRStringLiteral>( *memberAccess.builtinMetadataValue, stringType, expression->source );
				}
				// Fold ".name" / ".value" on a statically known enum variant.
				if( ( memberAccess.member == semantic::qualname::fields::Name ||
					  memberAccess.member == semantic::qualname::fields::Value ) &&
					memberAccess.object != nullptr &&
					memberAccess.object->kind == ast::Node::Kind::MemberAccessExpression ) {
					ast::nodes::MemberAccessExpression& variantAccess = static_cast<ast::nodes::MemberAccessExpression&>( *memberAccess.object );
					if( variantAccess.object != nullptr && variantAccess.object->kind == ast::Node::Kind::IdentifierExpression ) {
						std::string enumIdentifierName = static_cast<ast::nodes::IdentifierExpression&>( *variantAccess.object ).name;
						semantic::TypeSharedPointer enumLookupType = this->semanticAnalyzer.types().lookupType( enumIdentifierName );
						if( enumLookupType != nullptr && enumLookupType->kind == semantic::Type::Kind::Enum ) {
							semantic::EnumTypeSharedPointer enumType = std::static_pointer_cast<semantic::EnumType>( enumLookupType );
							semantic::EnumVariantInfo* variantInfo = enumType->findVariant( variantAccess.member );
							if( variantInfo != nullptr ) {
								if( memberAccess.member == semantic::qualname::fields::Name ) {
									semantic::TypeSharedPointer enumStringType = this->semanticAnalyzer.types().lookupType( semantic::qualname::classes::string::Name );
									if( enumStringType == nullptr ) {
										enumStringType = this->semanticAnalyzer.types().getString();
									}
									return std::make_shared<HIRStringLiteral>( variantInfo->name, enumStringType, expression->source );
								}
								return std::make_shared<HIRIntegerLiteral>(
									static_cast<uint64_t>( variantInfo->discriminant ),
									fmt::format( "{}", variantInfo->discriminant ),
									expression->semanticType,
									expression->source
								);
							}
						}
					}
				}
				HIRNodeSharedPointer objectExpression = this->lowerExpression( memberAccess.object );
				bool isPropertyAccess = false;
				semantic::TypeSharedPointer objectType = memberAccess.object->semanticType;
				if( objectType == nullptr ) {
					objectType = this->inferExpressionType( memberAccess.object );
				}
				if( objectType != nullptr && objectType->kind == semantic::Type::Kind::Optional ) {
					objectType = std::static_pointer_cast<semantic::OptionalType>( objectType )->inner;
				}
				if( objectType != nullptr ) {
					semantic::MethodInfo* methodInfo = nullptr;
					bool hasField = false;
					if( objectType->kind == semantic::Type::Kind::Class ) {
						semantic::ClassTypeSharedPointer classType = std::static_pointer_cast<semantic::ClassType>( objectType );
						methodInfo = classType->findMethod( memberAccess.member );
						hasField = ( classType->findField( memberAccess.member ) != nullptr );
						if( methodInfo == nullptr && hasField == false ) {
							std::string baseClassName = classType->name;
							size_t genericBracketPosition = baseClassName.find( '<' );
							if( genericBracketPosition != std::string::npos ) {
								baseClassName = baseClassName.substr( 0, genericBracketPosition );
							}
							semantic::TypeSharedPointer baseType = this->semanticAnalyzer.types().lookupType( baseClassName );
							if( baseType != nullptr && baseType->kind == semantic::Type::Kind::Class && baseType.get() != classType.get() ) {
								semantic::ClassTypeSharedPointer baseClassType = std::static_pointer_cast<semantic::ClassType>( baseType );
								methodInfo = baseClassType->findMethod( memberAccess.member );
								hasField = ( baseClassType->findField( memberAccess.member ) != nullptr );
							}
						}
					}
					else if( objectType->kind == semantic::Type::Kind::Interface ) {
						methodInfo = std::static_pointer_cast<semantic::InterfaceType>( objectType )->findMethod( memberAccess.member );
					}
					else if( objectType->kind == semantic::Type::Kind::Trait ) {
						methodInfo = std::static_pointer_cast<semantic::TraitType>( objectType )->findMethod( memberAccess.member );
					}
					else if( objectType->kind == semantic::Type::Kind::Struct ) {
						semantic::StructTypeSharedPointer structType = std::static_pointer_cast<semantic::StructType>( objectType );
						methodInfo = structType->findMethod( memberAccess.member );
						hasField = ( structType->findField( memberAccess.member ) != nullptr );
					}
					if( methodInfo != nullptr && methodInfo->isProperty && hasField == false ) {
						isPropertyAccess = true;
					}
				}
				if( isPropertyAccess ) {
					std::vector<HIRNodeSharedPointer> emptyArguments;
					return std::make_shared<HIRMethodCall>(
						std::move( objectExpression ),
						memberAccess.member,
						std::move( emptyArguments ),
						expression->semanticType,
						expression->source
					);
				}
				return std::make_shared<HIRFieldAccess>(
					std::move( objectExpression ),
					memberAccess.member,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::IndexExpression: {
				ast::nodes::IndexExpression& indexExpression = static_cast<ast::nodes::IndexExpression&>( *expression );
				HIRNodeSharedPointer objectExpression = this->lowerExpression( indexExpression.object );
				HIRNodeSharedPointer indexValue = this->lowerExpression( indexExpression.index );
				return std::make_shared<HIRIndexAccess>(
					std::move( objectExpression ),
					std::move( indexValue ),
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::ConstructExpression: {
				ast::nodes::ConstructExpression& constructExpression = static_cast<ast::nodes::ConstructExpression&>( *expression );
				semantic::TypeSharedPointer constructedType = expression->semanticType;
				if( constructedType == nullptr && constructExpression.type != nullptr ) {
					std::string typeName;
					if( constructExpression.type->kind == ast::Node::Kind::SimpleType ) {
						typeName = static_cast<ast::nodes::SimpleTypeNode&>( *constructExpression.type ).name;
					}
					else if( constructExpression.type->kind == ast::Node::Kind::GenericType ) {
						typeName = static_cast<ast::nodes::GenericTypeNode&>( *constructExpression.type ).name;
					}
					if( typeName.empty() == false ) {
						constructedType = std::make_shared<semantic::Type>( semantic::Type::Kind::Class, typeName );
					}
				}
				std::unordered_map<std::string, semantic::TypeSharedPointer> constructorSubstitutionMap = this->typeSubstitutionMap( constructedType );
				semantic::FunctionTypeSharedPointer constructorFunctionType = nullptr;
				std::vector<semantic::TypeSharedPointer> constructorParameterTypes;
				if( constructedType != nullptr && constructedType->kind == semantic::Type::Kind::Class ) {
					semantic::ClassTypeSharedPointer constructorClassType = std::dynamic_pointer_cast<semantic::ClassType>( constructedType );
					if( constructorClassType == nullptr ) {
						constructorFunctionType = nullptr;
					}
					else {
					std::vector<semantic::MethodInfo*> constructorCandidates;
					semantic::ClassTypeSharedPointer constructorWalker = constructorClassType;
					while( constructorWalker != nullptr && constructorCandidates.empty() ) {
						constructorCandidates = constructorWalker->findAllMethods( constructorWalker->name );
						constructorWalker = ( constructorWalker->baseClass != nullptr && constructorWalker->baseClass->kind == semantic::Type::Kind::Class )
							? std::static_pointer_cast<semantic::ClassType>( constructorWalker->baseClass ) : nullptr;
					}
					semantic::MethodInfo* selectedConstructor = nullptr;
					for( semantic::MethodInfo* candidate : constructorCandidates ) {
						if( candidate->type == nullptr || candidate->type->kind != semantic::Type::Kind::Function ) {
							continue;
						}
						semantic::FunctionTypeSharedPointer candidateFunction = std::static_pointer_cast<semantic::FunctionType>( candidate->type );
						if( candidateFunction->parameterTypes.size() == constructExpression.fields.size() ) {
							selectedConstructor = candidate;
							break;
						}
						if( selectedConstructor == nullptr ) {
							selectedConstructor = candidate;
						}
					}
					if( selectedConstructor != nullptr ) {
						constructorFunctionType = std::static_pointer_cast<semantic::FunctionType>( selectedConstructor->type );
						for( const semantic::TypeSharedPointer& parameterType : constructorFunctionType->parameterTypes ) {
							constructorParameterTypes.push_back( this->instantiateType( parameterType, constructorSubstitutionMap ) );
						}
					}
					}
				}
				std::vector<std::pair<std::string, HIRNodeSharedPointer>> constructorFields;
				size_t constructorFieldIndex = 0;
				for( const std::pair<std::string, ast::nodes::ExpressionSharedPointer>& field : constructExpression.fields ) {
					HIRNodeSharedPointer loweredField = this->lowerExpression( field.second );
					semantic::TypeSharedPointer expectedFieldType = nullptr;
					if( constructorFunctionType != nullptr ) {
						if( field.first.empty() == false ) {
							for( size_t parameterIndex = 0; parameterIndex < constructorFunctionType->parameterNames.size() && parameterIndex < constructorParameterTypes.size(); parameterIndex++ ) {
								if( constructorFunctionType->parameterNames[parameterIndex] == field.first ) {
									expectedFieldType = constructorParameterTypes[parameterIndex];
									break;
								}
							}
						}
						if( expectedFieldType == nullptr && constructorFieldIndex < constructorParameterTypes.size() ) {
							expectedFieldType = constructorParameterTypes[constructorFieldIndex];
						}
					}
					if( expectedFieldType != nullptr ) {
						loweredField = this->coerceToExpectedType( loweredField, expectedFieldType );
					}
					constructorFields.push_back( { field.first, loweredField } );
					constructorFieldIndex++;
				}
				return std::make_shared<HIRConstruct>(
					constructedType,
					std::move( constructorFields ),
					expression->source
				);
			}
			case ast::Node::Kind::CastExpression: {
				ast::nodes::CastExpression& castExpression = static_cast<ast::nodes::CastExpression&>( *expression );
				HIRNodeSharedPointer sourceExpression = this->lowerExpression( castExpression.expression );
				semantic::TypeSharedPointer targetType = this->resolveTypeNode( castExpression.targetType );
				return std::make_shared<HIRCast>( std::move( sourceExpression ), targetType, expression->source );
			}
			case ast::Node::Kind::AwaitExpression: {
				ast::nodes::AwaitExpression& awaitExpression = static_cast<ast::nodes::AwaitExpression&>( *expression );
				HIRNodeSharedPointer awaitedExpression = this->lowerExpression( awaitExpression.operand );
				return std::make_shared<HIRAwait>( std::move( awaitedExpression ), expression->semanticType, expression->source );
			}
			case ast::Node::Kind::YieldExpression: {
				ast::nodes::YieldExpression& yieldExpression = static_cast<ast::nodes::YieldExpression&>( *expression );
				HIRNodeSharedPointer yieldedExpression = this->lowerExpression( yieldExpression.value );
				return std::make_shared<HIRYield>( std::move( yieldedExpression ), expression->semanticType, expression->source );
			}
			case ast::Node::Kind::LambdaExpression: {
				ast::nodes::LambdaExpression& lambdaExpression = static_cast<ast::nodes::LambdaExpression&>( *expression );
				std::shared_ptr<HIRLambda> hirLambda = std::make_shared<HIRLambda>( expression->semanticType, expression->source );
				hirLambda->isAsyncLambda = lambdaExpression.isAsync;
				for( const ast::nodes::FunctionParameterSharedPointer& parameter : lambdaExpression.parameters ) {
					if( parameter != nullptr ) {
						hirLambda->parameterDescriptors.push_back( this->lowerParameter( *parameter ) );
					}
				}
				hirLambda->returnTypeDescriptor = this->resolveTypeNode( lambdaExpression.returnType );
				semantic::TypeSharedPointer lambdaReturnType = hirLambda->returnTypeDescriptor;
				if( lambdaReturnType == nullptr && expression->semanticType != nullptr && expression->semanticType->kind == semantic::Type::Kind::Callable ) {
					lambdaReturnType = std::static_pointer_cast<semantic::CallableType>( expression->semanticType )->returnType;
				}
				semantic::TypeSharedPointer savedLambdaReturnType = this->currentReturnType;
				this->currentReturnType = lambdaReturnType;
				hirLambda->lambdaBody = this->lowerStatementBlock( lambdaExpression.body, lambdaExpression.source );
				this->currentReturnType = savedLambdaReturnType;
				return hirLambda;
			}
			case ast::Node::Kind::MatchExpression: {
				ast::nodes::MatchExpression& matchExpression = static_cast<ast::nodes::MatchExpression&>( *expression );
				std::shared_ptr<HIRMatchExpression> hirMatch = std::make_shared<HIRMatchExpression>(
					this->lowerExpression( matchExpression.subject ),
					expression->semanticType,
					expression->source
				);
				for( const ast::nodes::ExpressionSharedPointer& pattern : matchExpression.patterns ) {
					hirMatch->matchPatterns.push_back( this->lowerExpression( pattern ) );
				}
				for( const ast::nodes::ExpressionSharedPointer& value : matchExpression.values ) {
					hirMatch->matchValues.push_back( this->lowerExpression( value ) );
				}
				if( matchExpression.defaultValue != nullptr ) {
					hirMatch->matchDefaultValue = this->lowerExpression( matchExpression.defaultValue );
				}
				return hirMatch;
			}
			case ast::Node::Kind::ArrayExpression: {
				ast::nodes::ArrayExpression& arrayExpression = static_cast<ast::nodes::ArrayExpression&>( *expression );
				semantic::TypeSharedPointer elementExpectedType = nullptr;
				if( expression->semanticType != nullptr && expression->semanticType->kind == semantic::Type::Kind::Class ) {
					semantic::ClassTypeSharedPointer classType = std::static_pointer_cast<semantic::ClassType>( expression->semanticType );
					if( classType->genericParameters.empty() == false ) {
						std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator elementSub = classType->typeSubstitutions.find( classType->genericParameters[0]->name );
						if( elementSub != classType->typeSubstitutions.end() ) {
							elementExpectedType = elementSub->second;
						}
					}
				}
				std::vector<HIRNodeSharedPointer> elementExpressions;
				for( const ast::nodes::ExpressionSharedPointer& element : arrayExpression.elements ) {
					HIRNodeSharedPointer loweredElement = this->lowerExpression( element );
					if( elementExpectedType != nullptr ) {
						loweredElement = this->coerceToExpectedType( loweredElement, elementExpectedType );
					}
					elementExpressions.push_back( loweredElement );
				}
				return std::make_shared<HIRArrayLiteral>( std::move( elementExpressions ), expression->semanticType, expression->source );
			}
			case ast::Node::Kind::TupleExpression: {
				ast::nodes::TupleExpression& tupleExpression = static_cast<ast::nodes::TupleExpression&>( *expression );
				semantic::TypeSharedPointer tupleElementExpectedType = nullptr;
				if( expression->semanticType != nullptr && expression->semanticType->kind == semantic::Type::Kind::Class ) {
					semantic::ClassTypeSharedPointer tupleClassType = std::static_pointer_cast<semantic::ClassType>( expression->semanticType );
					if( tupleClassType->genericParameters.empty() == false && tupleClassType->genericParameters[0] != nullptr ) {
						std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator elementSubstitution =
							tupleClassType->typeSubstitutions.find( tupleClassType->genericParameters[0]->name );
						if( elementSubstitution != tupleClassType->typeSubstitutions.end() ) {
							tupleElementExpectedType = elementSubstitution->second;
						}
					}
				}
				std::vector<HIRNodeSharedPointer> elementExpressions;
				for( const ast::nodes::ExpressionSharedPointer& element : tupleExpression.elements ) {
					HIRNodeSharedPointer loweredElement = this->lowerExpression( element );
					if( tupleElementExpectedType != nullptr ) {
						loweredElement = this->coerceToExpectedType( loweredElement, tupleElementExpectedType );
					}
					elementExpressions.push_back( loweredElement );
				}
				return std::make_shared<HIRTupleLiteral>( std::move( elementExpressions ), expression->semanticType, expression->source );
			}
			case ast::Node::Kind::TypeReferenceExpression: {
				ast::nodes::TypeReferenceExpression& typeReference = static_cast<ast::nodes::TypeReferenceExpression&>( *expression );
				return std::make_shared<HIRTypeReference>( typeReference.typeName, expression->semanticType, expression->source );
			}
			case ast::Node::Kind::InstanceofExpression: {
				ast::nodes::InstanceofExpression& instanceofExpression = static_cast<ast::nodes::InstanceofExpression&>( *expression );
				HIRNodeSharedPointer checkedExpression = this->lowerExpression( instanceofExpression.object );
				semantic::TypeSharedPointer checkedType = this->resolveTypeNode( instanceofExpression.targetType );
				return std::make_shared<HIRInstanceOf>( std::move( checkedExpression ), checkedType, expression->source );
			}
			case ast::Node::Kind::SubclassofExpression: {
				ast::nodes::SubclassofExpression& subclassofExpression = static_cast<ast::nodes::SubclassofExpression&>( *expression );
				semantic::TypeSharedPointer childType = this->resolveTypeNode( subclassofExpression.sourceType );
				semantic::TypeSharedPointer parentType = this->resolveTypeNode( subclassofExpression.targetType );
				return std::make_shared<HIRSubclassOf>( childType, parentType, expression->source );
			}
			case ast::Node::Kind::RangeExpression: {
				ast::nodes::RangeExpression& rangeExpression = static_cast<ast::nodes::RangeExpression&>( *expression );
				HIRNodeSharedPointer rangeStart = this->lowerExpression( rangeExpression.start );
				HIRNodeSharedPointer rangeEnd = this->lowerExpression( rangeExpression.end );
				return std::make_shared<HIRRangeExpression>(
					std::move( rangeStart ),
					std::move( rangeEnd ),
					rangeExpression.inclusive,
					expression->semanticType,
					expression->source
				);
			}
			case ast::Node::Kind::ComprehensionExpression: {
				ast::nodes::ComprehensionExpression& comprehensionExpression = static_cast<ast::nodes::ComprehensionExpression&>( *expression );
				std::shared_ptr<HIRComprehension> hirComprehension = std::make_shared<HIRComprehension>( expression->semanticType, expression->source );
				hirComprehension->bodyExpression = this->lowerExpression( comprehensionExpression.bodyExpression );
				if( comprehensionExpression.keyExpression != nullptr ) {
					hirComprehension->keyExpression = this->lowerExpression( comprehensionExpression.keyExpression );
				}
				hirComprehension->conditionExpression = this->lowerExpression( comprehensionExpression.condition );
				hirComprehension->iterableExpression = this->lowerExpression( comprehensionExpression.iterable );
				hirComprehension->iteratorVariableName = comprehensionExpression.variable;
				hirComprehension->iteratorVariableType = this->resolveTypeNode( comprehensionExpression.variableType );
				switch( comprehensionExpression.comprehensionKind ) {
					case ast::nodes::ComprehensionExpression::ComprehensionKind::List:
						hirComprehension->comprehensionKind = HIRComprehension::ComprehensionKind::List;
						break;
					case ast::nodes::ComprehensionExpression::ComprehensionKind::Set:
						hirComprehension->comprehensionKind = HIRComprehension::ComprehensionKind::Set;
						break;
					case ast::nodes::ComprehensionExpression::ComprehensionKind::Map:
						hirComprehension->comprehensionKind = HIRComprehension::ComprehensionKind::Map;
						break;
				}
				return hirComprehension;
			}
			case ast::Node::Kind::MapLiteralExpression: {
				ast::nodes::MapLiteralExpression& mapLiteral = static_cast<ast::nodes::MapLiteralExpression&>( *expression );
				semantic::TypeSharedPointer keyExpectedType = nullptr;
				semantic::TypeSharedPointer valueExpectedType = nullptr;
				if( expression->semanticType != nullptr && expression->semanticType->kind == semantic::Type::Kind::Class ) {
					semantic::ClassTypeSharedPointer classType = std::static_pointer_cast<semantic::ClassType>( expression->semanticType );
					if( classType->genericParameters.size() >= 2 ) {
						std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator keySub = classType->typeSubstitutions.find( classType->genericParameters[0]->name );
						if( keySub != classType->typeSubstitutions.end() ) {
							keyExpectedType = keySub->second;
						}
						std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator valueSub = classType->typeSubstitutions.find( classType->genericParameters[1]->name );
						if( valueSub != classType->typeSubstitutions.end() ) {
							valueExpectedType = valueSub->second;
						}
					}
				}
				std::vector<std::pair<HIRNodeSharedPointer, HIRNodeSharedPointer>> hirEntries;
				for( const std::pair<ast::nodes::ExpressionSharedPointer, ast::nodes::ExpressionSharedPointer>& entry : mapLiteral.entries ) {
					HIRNodeSharedPointer loweredKey = this->lowerExpression( entry.first );
					HIRNodeSharedPointer loweredValue = this->lowerExpression( entry.second );
					if( keyExpectedType != nullptr ) {
						loweredKey = this->coerceToExpectedType( loweredKey, keyExpectedType );
					}
					if( valueExpectedType != nullptr ) {
						loweredValue = this->coerceToExpectedType( loweredValue, valueExpectedType );
					}
					hirEntries.push_back( { loweredKey, loweredValue } );
				}
				return std::make_shared<HIRMapLiteral>( std::move( hirEntries ), expression->semanticType, expression->source );
			}
			case ast::Node::Kind::SetLiteralExpression: {
				ast::nodes::SetLiteralExpression& setLiteral = static_cast<ast::nodes::SetLiteralExpression&>( *expression );
				semantic::TypeSharedPointer elementExpectedType = nullptr;
				if( expression->semanticType != nullptr && expression->semanticType->kind == semantic::Type::Kind::Class ) {
					semantic::ClassTypeSharedPointer classType = std::static_pointer_cast<semantic::ClassType>( expression->semanticType );
					if( classType->genericParameters.empty() == false ) {
						std::unordered_map<std::string, semantic::TypeSharedPointer>::const_iterator elementSub = classType->typeSubstitutions.find( classType->genericParameters[0]->name );
						if( elementSub != classType->typeSubstitutions.end() ) {
							elementExpectedType = elementSub->second;
						}
					}
				}
				std::vector<HIRNodeSharedPointer> elementExpressions;
				for( const ast::nodes::ExpressionSharedPointer& element : setLiteral.elements ) {
					HIRNodeSharedPointer loweredElement = this->lowerExpression( element );
					if( elementExpectedType != nullptr ) {
						loweredElement = this->coerceToExpectedType( loweredElement, elementExpectedType );
					}
					elementExpressions.push_back( loweredElement );
				}
				return std::make_shared<HIRSetLiteral>( std::move( elementExpressions ), expression->semanticType, expression->source );
			}
			default:
				return nullptr;
		}
	}
	
	std::shared_ptr<HIRIf> HIRLowering::desugarIfStatement( ast::nodes::IfStatement& ifStatement ) {
		HIRNodeSharedPointer branchCondition = this->lowerExpression( ifStatement.condition );
		std::shared_ptr<HIRBlock> thenBranch = this->lowerStatementBlock( ifStatement.thenBody, ifStatement.source );
		HIRNodeSharedPointer elseBranch = nullptr;
		if( ifStatement.elifBranches.empty() == false ) {
			HIRNodeSharedPointer currentElse = nullptr;
			if( ifStatement.elseBody.empty() == false ) {
				currentElse = this->lowerStatementBlock( ifStatement.elseBody, ifStatement.source );
			}
			for( int elifIndex = static_cast<int>( ifStatement.elifBranches.size() ) - 1; elifIndex >= 0; elifIndex-- ) {
				const std::pair<ast::nodes::ExpressionSharedPointer, std::vector<ast::nodes::StatementSharedPointer>>& elifBranch = ifStatement.elifBranches[elifIndex];
				HIRNodeSharedPointer elifCondition = this->lowerExpression( elifBranch.first );
				std::shared_ptr<HIRBlock> elifBody = this->lowerStatementBlock( elifBranch.second, ifStatement.source );
				currentElse = std::make_shared<HIRIf>(
					std::move( elifCondition ),
					std::move( elifBody ),
					std::move( currentElse ),
					ifStatement.source
				);
			}
			elseBranch = std::move( currentElse );
		}
		else if( ifStatement.elseBody.empty() == false ) {
			elseBranch = this->lowerStatementBlock( ifStatement.elseBody, ifStatement.source );
		}
		return std::make_shared<HIRIf>(
			std::move( branchCondition ),
			std::move( thenBranch ),
			std::move( elseBranch ),
			ifStatement.source
		);
	}
	
	std::shared_ptr<HIRLoop> HIRLowering::desugarForStatement( ast::nodes::ForStatement& forStatement ) {
		std::shared_ptr<HIRLoop> hirLoop = std::make_shared<HIRLoop>( forStatement.source );
		hirLoop->loopVariableName = forStatement.variable;
		hirLoop->loopVariableName2 = forStatement.variable2;
		hirLoop->loopVariableType = this->resolveTypeNode( forStatement.variableType );
		hirLoop->loopVariableType2 = this->resolveTypeNode( forStatement.variableType2 );
		if( forStatement.isCStyle ) {
			hirLoop->loopInitializer = this->lowerExpression( forStatement.initializer );
			hirLoop->loopCondition = this->lowerExpression( forStatement.condition );
			if( forStatement.update != nullptr ) {
				hirLoop->loopUpdate = this->lowerStatement( forStatement.update );
			}
		}
		else {
			hirLoop->isIteratorLoop = true;
			hirLoop->iterableExpression = this->lowerExpression( forStatement.iterable );
		}
		hirLoop->loopBody = this->lowerStatementBlock( forStatement.body, forStatement.source );
		return hirLoop;
	}
	
	std::shared_ptr<HIRLoop> HIRLowering::desugarWhileStatement( ast::nodes::WhileStatement& whileStatement ) {
		std::shared_ptr<HIRLoop> hirLoop = std::make_shared<HIRLoop>( whileStatement.source );
		hirLoop->loopCondition = this->lowerExpression( whileStatement.condition );
		hirLoop->loopBody = this->lowerStatementBlock( whileStatement.body, whileStatement.source );
		return hirLoop;
	}
	
	HIRParameterDescriptor HIRLowering::lowerParameter( ast::nodes::FunctionParameterNode& parameter ) {
		HIRParameterDescriptor descriptor;
		descriptor.parameterName = parameter.name;
		descriptor.parameterType = this->resolveTypeNode( parameter.type );
		if( parameter.defaultValue != nullptr ) {
			descriptor.defaultValueExpression = this->lowerExpression( parameter.defaultValue );
		}
		descriptor.isSelfParameter = parameter.isSelf;
		descriptor.isVariadicParameter = parameter.isVariadic;
		descriptor.isMutableParameter = parameter.isMutable;
		descriptor.isReferenceParameter = parameter.isReference;
		descriptor.isKeywordParameter = parameter.isKeyword;
		descriptor.isPropertyParameter = parameter.isProperty;
		descriptor.propertyAccess = parameter.propertyAccess;
		descriptor.isReadonlyProperty = parameter.isReadonly;
		return descriptor;
	}
	
	HIRFieldDescriptor HIRLowering::lowerFieldDeclaration( ast::nodes::FieldDeclarationNode& field, int fieldIndex ) {
		HIRFieldDescriptor descriptor;
		descriptor.fieldName = field.name;
		descriptor.fieldType = this->resolveTypeNode( field.type );
		descriptor.fieldIndex = fieldIndex;
		descriptor.fieldAccess = field.access;
		descriptor.isStaticField = field.isStatic;
		descriptor.isFinalField = field.isFinal;
		descriptor.isReadonlyField = field.isReadonly;
		if( field.defaultValue != nullptr ) {
			descriptor.defaultValueExpression = this->lowerExpression( field.defaultValue );
		}
		else if( descriptor.fieldType && descriptor.fieldType->kind == semantic::Type::Kind::Optional ) {
			descriptor.defaultValueExpression = std::make_shared<HIRNoneLiteral>( descriptor.fieldType, field.source );
		}
		return descriptor;
	}
	
	HIRGenericParameterDescriptor HIRLowering::lowerGenericParameter( ast::nodes::GenericParameterNode& genericParameter ) {
		HIRGenericParameterDescriptor descriptor;
		descriptor.parameterName = genericParameter.name;
		descriptor.defaultType = this->resolveTypeNode( genericParameter.defaultType );
		for( const ast::nodes::TypeNodeSharedPointer& constraint : genericParameter.constraints ) {
			semantic::TypeSharedPointer resolvedConstraint = this->resolveTypeNode( constraint );
			if( resolvedConstraint != nullptr ) {
				descriptor.constraintTypes.push_back( resolvedConstraint );
			}
		}
		return descriptor;
	}
	
} // namespace uranite::ir::hir
