import Cxx
import CxxStdlib
import SwiftGui

nonisolated(unsafe) let current = UnsafeMutablePointer<CChar>.allocate(capacity: 64)

let status = GuiShim.Run("swift_gui", "Clicked 0 times") { clicks in
    for (index, byte) in "Clicked \(clicks) times".utf8CString.enumerated() {
        current[index] = byte
    }
    return UnsafePointer(current)
}
if status != 0 {
    print("swift_gui: the window did not open")
}
