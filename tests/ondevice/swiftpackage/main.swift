import Shapes

let shapes: [any Shape] = [Rect(Vec2(3, 4) + Vec2(0, 1)), Square(5)]
print("shapes", describe(shapes))
print("total", totalArea(shapes))
print("swift-package-ok")
