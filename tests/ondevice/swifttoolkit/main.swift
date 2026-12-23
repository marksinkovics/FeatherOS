import Cxx
import CxxStdlib
import Toolkit

final class Counter {
    var clicks = 0
    let label: FeatherOS.UI.Label

    init(label: FeatherOS.UI.Label) { self.label = label }

    func clicked() {
        clicks += 1
        SwiftToolkit.SetText(label, "Clicked \(clicks) times")
    }
}

let name = "swift_toolkit"
let peer = SwiftToolkit.NewPeer()!
guard peer.Connect(nil, 2000) else {
    print("swift_toolkit: no compositor")
    exit(1)
}
let connection = SwiftToolkit.NewConnection(peer)!
guard connection.Open(name) else {
    print("swift_toolkit: the connection did not open")
    exit(1)
}
let application = SwiftToolkit.NewApplication(connection)!
application.SetQuitsWithLastWindow(true)
guard let window = application.OpenWindow(name, FeatherOS.UI.Size(width: 240, height: 120)) else {
    print("swift_toolkit: the window did not open")
    exit(1)
}
let column = SwiftToolkit.NewColumn(window, name)!
let counter = Counter(label: SwiftToolkit.AddLabel(column, "Clicked 0 times")!)
_ = SwiftToolkit.AddButton(column, "Click", { context in
    Unmanaged<Counter>.fromOpaque(context!).takeUnretainedValue().clicked()
}, Unmanaged.passUnretained(counter).toOpaque())
exit(application.Run())
