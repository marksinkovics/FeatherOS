import _Concurrency

actor Bank {
    private var balance = 0
    func deposit(_ n: Int) { balance += n }
    func total() -> Int { balance }
}

func square(_ n: Int) async -> Int { n * n }

@main
struct Probe {
    static func main() async {
        let bank = Bank()
        await withTaskGroup(of: Int.self) { group in
            for i in 1...5 { group.addTask { await square(i) } }
            for await v in group { await bank.deposit(v) }
        }
        async let a = square(6)
        async let b = square(7)
        let both = await (a, b)
        let t = Task { await square(8) }
        print("actor", await bank.total(), both, await t.value)
        print("p1-ok")
    }
}
