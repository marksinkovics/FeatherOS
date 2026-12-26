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

let name = "hello-ui-swift"
let peer = SwiftToolkit.NewPeer()!
guard peer.Connect(nil, 2000) else {
    print("hello-ui-swift: no compositor")
    exit(1)
}
let connection = SwiftToolkit.NewConnection(peer)!
guard connection.Open(name) else {
    print("hello-ui-swift: the connection did not open")
    exit(1)
}
let application = SwiftToolkit.NewApplication(connection)!
application.SetQuitsWithLastWindow(true)
guard let window = application.OpenWindow(name, FeatherOS.UI.Size(width: 260, height: 120)) else {
    print("hello-ui-swift: the window did not open")
    exit(1)
}
let column = SwiftToolkit.NewColumn(window, name)!
let counter = Counter(label: SwiftToolkit.AddLabel(column, "Hello from FeatherOS Swift")!)
_ = SwiftToolkit.AddButton(column, "Click", { context in
    Unmanaged<Counter>.fromOpaque(context!).takeUnretainedValue().clicked()
}, Unmanaged.passUnretained(counter).toOpaque())
exit(application.Run())
