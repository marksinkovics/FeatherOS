import _Concurrency

func square(_ n: Int) async -> Int { n * n }

@main
struct Probe {
    static func main() async {
        let t = Task { await square(8) }
        print("task", await t.value)
        print("p5-ok")
    }
}
