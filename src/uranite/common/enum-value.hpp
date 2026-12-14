//
// @author hxAri (hxari)
// @create 2026-12-13 00:00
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

#ifndef _URANITE_COMMON_ENUM_VALUE_HPP_
#define _URANITE_COMMON_ENUM_VALUE_HPP_

#include <cstdint>

#include "uranite/ast/node.hpp"

namespace uranite::common {
	
	/**
	 * @brief Evaluates an enum variant backed-value expression to a signed
	 *        integer when it is a compile-time constant.
	 *
	 * Enum variants may declare explicit backed values such as `unit OK 200`,
	 * `unit EST -18000`, or hexadecimal literals. Negative values arrive as a
	 * unary-minus expression wrapping an integer literal, so a plain literal
	 * check would silently fall back to sequential discriminants.
	 *
	 * Parameters:
	 *     expression (const ast::nodes::ExpressionSharedPointer&):
	 *         The AST expression carrying the declared variant value.
	 *     result (int64_t&):
	 *         Receives the evaluated constant on success.
	 *
	 * Returns:
	 *     bool:
	 *         True when the expression is a constant signed integer, false
	 *         otherwise (the caller should then use a sequential fallback).
	 *
	 * Complexity:
	 *     Time: O(depth of the constant expression)
	 *     Space: O(1)
	 */
	inline bool evaluateEnumBackedValue( const ast::nodes::ExpressionSharedPointer& expression, int64_t& result ) {
		if( expression == nullptr ) {
			return false;
		}
		if( expression->kind == ast::Node::Kind::IntegerLiteral ) {
			ast::nodes::IntegerLiteralExpression& integerLiteral = static_cast<ast::nodes::IntegerLiteralExpression&>( *expression );
			result = integerLiteral.value;
			return true;
		}
		if( expression->kind == ast::Node::Kind::CharLiteral ) {
			ast::nodes::CharLiteralExpression& charLiteral = static_cast<ast::nodes::CharLiteralExpression&>( *expression );
			result = static_cast<int64_t>( charLiteral.value );
			return true;
		}
		if( expression->kind == ast::Node::Kind::UnaryExpression ) {
			ast::nodes::UnaryExpression& unaryExpression = static_cast<ast::nodes::UnaryExpression&>( *expression );
			int64_t operandValue = 0;
			if( evaluateEnumBackedValue( unaryExpression.operand, operandValue ) == false ) {
				return false;
			}
			if( unaryExpression.operation == token::Type::Minus ) {
				result = -operandValue;
				return true;
			}
			if( unaryExpression.operation == token::Type::Plus ) {
				result = operandValue;
				return true;
			}
		}
		return false;
	}
	
} // namespace uranite::common

#endif // end _URANITE_COMMON_ENUM_VALUE_HPP_
