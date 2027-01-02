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

public enum SpareA { case a(Int8), b(AnyObject), c }
public enum SpareB { case p(Base), q(Base), r, s, t, u, v }
public enum SpareC { case x(String), y(Int), z }
public enum SpareD { case u(Int8), v(Bool), w }
public enum SpareE { case a(Color), b(Base), c }
public enum SpareF { case a(Base), b(Base), c(Base), d(Base), e(Base), f, g }
public enum SpareSole { case a(Base), b, c, d }
public var gSpareA = SpareA.c
public var gSpareB = SpareB.r
public var gSpareC = SpareC.z
public var gSpareD = SpareD.w
public var gSpareE = SpareE.c
public var gSpareF = SpareF.f
public var gSpareSole = SpareSole.b
public var gSpareOptional: SpareA? = nil
public var gSpareOptionalB: SpareB? = nil

public struct Holds { var a: any Shape; var b: [any Shape]; var c: (Int, any Shape); var d: (any Shape)?; var e: (x: Int, y: Int) }
public var gHolds = Holds(a: Point(x: 0, y: 0), b: [], c: (0, Point(x: 0, y: 0)), d: nil, e: (x: 0, y: 0))
public var gShapeTuple: (Int, any Shape) = (0, Point(x: 0, y: 0))
public var gShapeArray: [any Shape] = []
public var gAnyOptional: Any? = nil
public var gNamedOptional: (any Named)? = nil
public var gNestedOptional: Int?? = nil
public var gLabeled: (a: Int, b: String) = (0, "")

public var gSubstring: Substring = ""
public var gArraySlice: ArraySlice<Int> = []
public var gContiguous: ContiguousArray<Int> = []
public var gRange: Range<Int> = 0..<0
public var gClosedRange: ClosedRange<Int> = 0...0
public var gRangeFrom: PartialRangeFrom<Int> = 0...
public var gRangeUpTo: PartialRangeUpTo<Int> = ..<0
public var gRangeThrough: PartialRangeThrough<Int> = ...0
public var gCharacter: Character = "a"
public var gScalar: Unicode.Scalar = "a"
public var gResult: Result<Int, MyError> = .success(0)
public var gStatic: StaticString = ""
public var gObjectId = ObjectIdentifier(gDerived)
public var gPointer: UnsafePointer<Int>? = nil
public var gMutablePointer: UnsafeMutablePointer<Int>? = nil
public var gRawPointer: UnsafeRawPointer? = nil
public var gBuffer: UnsafeBufferPointer<Int> = UnsafeBufferPointer(start: nil, count: 0)
public var gFloat: Float = 0
public var gDictionaryStrings: [String: Int] = [:]
public var gSetInts: Set<Int> = []
public enum MyError: Error { case bad }
public var gRawPlain = UnsafeRawPointer(bitPattern: 0x1000)!
public var gPointerPlain = UnsafeMutablePointer<Int>(bitPattern: 0x1000)!
public var gCharacterOptional: Character? = nil
public var gSliceOptional: ArraySlice<Int>? = nil
public var gRangeOptional: Range<Int>? = nil
public var gSubstringOptional: Substring? = nil
public var gDoubleBox = Pair(item: 1.5)
public var gResultString: Result<String, MyError> = .success("")
public var gDict2: [Int: String] = [:]
public var gSetStrings: Set<String> = []
public var gRangeDouble: Range<Double> = 0..<1
public final class ResNode { public var v = 0; public init() {} }
public final class ResBad: Error { public var code = 0; public init() {} }
public var gResultBoth: Result<ResBad, ResBad> = .success(ResBad())
public var gResultNodeBad: Result<ResNode, ResBad> = .success(ResNode())
public var gResultNodeErr: Result<ResNode, any Error> = .success(ResNode())
public var gResultStrBad: Result<String, ResBad> = .success("")
public var gResultInt8Bad: Result<Int8, ResBad> = .success(0)
public struct PtrLeaf { public var value = 0 }
public struct PtrNode { public var tag = 0; public var leaf: UnsafeMutablePointer<PtrLeaf>? = nil }
public var gPtrNode = UnsafeMutablePointer<PtrNode>(bitPattern: 0x1000)!
public var gPtrHolder = PtrNode()
public var gArrayPoint: [Point] = []
public var gArrayPairInt: [Pair<Int>] = []
public var gPairArray = Pair(item: [1, 2])
public var gPairOptInt: Pair<Int?> = Pair(item: nil)
public var gOptHolder: Holder<Int>? = nil
public var gHolderPoint = Holder(Point(x: 1, y: 2))
public var gHolderArray = Holder([1])
public var gHolderPair = Holder(Pair(item: 1))
public var gOptPair: Pair<Int>? = nil
public var gArrayBox: [Box] = []
public var gOptPoint: Point? = nil
public var gPairOptBox: Pair<Box?> = Pair(item: nil)
public var gHolderOptHolder = Holder<Holder<Int>?>(nil)
public var gPairDict: Pair<[String: Int]> = Pair(item: [:])
public var gHolderDict = Holder<[String: Int]>([:])
public var gPairSet: Pair<Set<Int>> = Pair(item: [])
public var gPairArrayPoint: Pair<[Point]> = Pair(item: [])
public var gPairTwoArrays = Pair2(first: [1], second: ["a"])
public var gNestedOpt: Int?? = nil
public var gNestedOptBox: Box?? = nil
public var gOptMode: Mode? = nil
public var gOptTuple: (Int, Int)? = nil
public var gOptString2: String?? = nil
public var gOptArrayOpt: [Int]?? = nil
public var gResultPoint: Result<Point, MyError> = .failure(.bad)
public var gResultVoid: Result<Void, MyError> = .success(())
public var gOptResult: Result<Int, MyError>? = nil
public var gOptSet: Set<Int>? = nil
public var gArrayOpt: [Int?] = []
public var gArrayResult: [Result<Int, MyError>] = []
public var gOptRange: ClosedRange<Int>? = nil
public var gDictArray: [String: [Int]] = [:]
public var gArrayArray: [[Int]] = []
public var gOptOptString: Substring?? = nil
