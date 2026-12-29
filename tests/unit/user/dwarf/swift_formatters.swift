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

public struct Pair2<A, B> { var first: A; var second: B }
public struct Wrap<T> { var items: [T]; var maybe: T?; var count: Int }
public struct Nest<T> { var inner: Pair<T>; var tag: Int8 }
public enum Maybe<T> { case none; case some(T) }
public class Holder<T>
{
    var value: T
    var count = 0
    init(_ value: T) { self.value = value }
}

public var gPair2 = Pair2(first: 1, second: "x")
public var gPairString = Pair(item: "")
public var gWrap = Wrap<Int8>(items: [], maybe: nil, count: 0)
public var gNest = Nest(inner: Pair(item: 0.5), tag: 0)
public var gMaybe = Maybe<Int>.none
public var gHolder = Holder(7)
public var gPairPoint = Pair(item: Point(x: 1, y: 2))
public var gPairBox = Pair(item: Box())
public var gNested = Pair(item: Pair(item: 1))
public var gBase: Base = Derived()
public var gFn: (Int) -> Int = { $0 }

public enum Figure { case circle(Int); case rect(Int, Int); case none; case point }
public indirect enum Chain { case end; case link(Int, Chain) }
public struct Wide: Shape { var a: Int; var b: Int; var c: Int; var d: Int; public var sides: Int { a } }
public protocol Named: AnyObject { var tag: Int { get } }
public final class Tagged: Named { public var tag = 1; var title = "t" }
public final class Link { var count = 1; weak var next: Link?; unowned var up: Link?; var spare = 2 }

public var gAnyShape: any Shape = Point(x: 0, y: 0)
public var gAny: Any = 0
public var gAnyObject: AnyObject = Tagged()
public var gNamed: any Named = Tagged()
public var gFigure = Figure.none
public var gChain = Chain.end
public var gLink = Link()
