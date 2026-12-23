import Cxx
import CxxStdlib
import InteropDemo

let next = Demo.NextColor(.Red)
print("interop-color green \(next == .Green) answer \(Demo.Answer)")

let sum = Demo.Point(x: 1, y: 2) + Demo.Point(x: 3, y: 4)
print("interop-point \(sum.x) \(sum.y) equal \(sum == Demo.Point(x: 4, y: 6))")

let box = Demo.IntBox(value: 7)
print("interop-box \(box.Get())")

var listed = ""
for value in Demo.Squares(4) {
    listed += "\(value) "
}
print("interop-squares \(listed)")

let greeting = Demo.Greeting(std.string_view("swift"))
print("interop-string \(String(greeting)) equal \(greeting == std.string("hello, swift"))")
print("swift-interop-ok")
