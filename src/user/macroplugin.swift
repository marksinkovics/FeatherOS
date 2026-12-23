// A macro plugin executable: swift-frontend spawns it with -load-plugin-executable and talks to
// it over standard input and output (docs/plans/l4-plugin.md).
import SwiftCompilerPlugin
import SwiftSyntax
import SwiftSyntaxBuilder
import SwiftSyntaxMacros

public struct StringifyMacro: ExpressionMacro {
    public static func expansion(
        of node: some FreestandingMacroExpansionSyntax,
        in context: some MacroExpansionContext
    ) throws -> ExprSyntax {
        guard let argument = node.arguments.first?.expression else {
            throw MacroError.message("#stringify needs one argument")
        }
        return "(\(argument), \(literal: argument.description))"
    }
}

public struct AddDescriptionMacro: MemberMacro {
    public static func expansion(
        of node: AttributeSyntax,
        providingMembersOf declaration: some DeclGroupSyntax,
        conformingTo protocols: [TypeSyntax],
        in context: some MacroExpansionContext
    ) throws -> [DeclSyntax] {
        let name = declaration.as(StructDeclSyntax.self)?.name.text ?? "?"
        return ["var macroDescription: String { \"\(raw: name)\" }"]
    }
}

enum MacroError: Error, CustomStringConvertible {
    case message(String)

    var description: String {
        switch self {
        case .message(let text): return text
        }
    }
}

struct FeatherMacros: CompilerPlugin {
    let providingMacros: [Macro.Type] = [StringifyMacro.self, AddDescriptionMacro.self]
}

try FeatherMacros.main()
