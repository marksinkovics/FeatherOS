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
