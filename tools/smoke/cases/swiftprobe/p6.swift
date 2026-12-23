import _Concurrency

func square(_ n: Int) async -> Int { n * n }

@main
struct Probe {
    static func main() async {
        async let a = square(6)
        async let b = square(7)
        print("async let", await (a, b))
        print("p6-ok")
    }
}
