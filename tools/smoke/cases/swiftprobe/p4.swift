import _Concurrency

actor Bank {
    private var balance = 0
    func deposit(_ n: Int) { balance += n }
    func total() -> Int { balance }
}

@main
struct Probe {
    static func main() async {
        let bank = Bank()
        await bank.deposit(5)
        print("actor", await bank.total())
        print("p4-ok")
    }
}
