import _Concurrency

func square(_ n: Int) async -> Int { n * n }

@main
struct Probe {
    static func main() async {
        let total = await withTaskGroup(of: Int.self, isolation: nil) { group in
            for i in 1...5 { group.addTask { await square(i) } }
            var sum = 0
            for await v in group { sum += v }
            return sum
        }
        print("group", total)
        print("p8-ok")
    }
}
