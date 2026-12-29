// Fixture for the Swift formatter tests: one global of each type. Built with the repo's Swift
// toolchain (see build_fixtures.sh).
public struct Point { var x: Int; var y: Double }
public class Box { var value = 1 }
public enum Mode { case on, off }
public protocol Shape { var sides: Int { get } }
extension Point: Shape { public var sides: Int { x } }
public struct Pair<T> { var item: T }

public var gInt: Int = 0
public var gDouble: Double = 0
public var gBool: Bool = false
public var gSmall: Int8 = 0
public var gString: String = ""
public var gArray: [Int] = []
public var gStrings: [String] = []
public var gOptional: Int? = nil
public var gOptionalString: String? = nil
public var gDictionary: [String: Int] = [:]
public var gPoint = Point(x: 0, y: 0)
public var gBox: Box? = nil
public var gMode = Mode.on
public var gTuple: (Int, String) = (0, "")
public var gClosure: ((Int) -> Int)? = nil
public var gShape: Shape? = nil
public var gPair = Pair(item: 1)

@inline(never) public func touch() -> Int { gInt + gArray.count }

public struct Inner { var a: Int8; var b: Bool }
public struct Rec
{
    var count: Int
    var ratio: Double
    var flag: Bool
    var name: String
    var items: [Int]
    var maybe: Int?
    var inner: Inner
    var pair: (Int, String)
}
public class Base { var id = 1 }
public class Derived: Base
{
    var label = "x"
    var next: Derived? = nil
}
public enum Color { case red, green, blue }
public enum Reply { case none; case value(Int); case other }

public var gRec = Rec(count: 0, ratio: 0, flag: false, name: "", items: [], maybe: nil,
                      inner: Inner(a: 0, b: false), pair: (0, ""))
public var gDerived = Derived()
public var gColor = Color.red
public var gReply = Reply.none
public var gColors: [Color] = []
