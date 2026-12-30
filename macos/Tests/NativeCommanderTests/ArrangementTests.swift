import XCTest

@testable import NativeCommander

final class ArrangementTests: XCTestCase {
    private let area = CGRect(x: 0, y: 0, width: 402, height: 202)

    private func places(_ arrangement: Arrangement) -> [CGRect] {
        arrangement.places(in: area, gap: 2, least: 50)
    }

    func testPanesFillTheRoom() {
        XCTAssertEqual(
            places(.beside(2)),
            [CGRect(x: 0, y: 0, width: 200, height: 202), CGRect(x: 202, y: 0, width: 200, height: 202)])
        XCTAssertEqual(
            places(.init(stacked: true, [1, 2])),
            [
                CGRect(x: 0, y: 0, width: 402, height: 100), CGRect(x: 0, y: 102, width: 200, height: 100),
                CGRect(x: 202, y: 102, width: 200, height: 100),
            ])
        for count in 1...Arrangement.most {
            for one in Arrangement.ready(count) {
                XCTAssertEqual(one.count, count)
                let places = places(one)
                XCTAssertEqual(places.count, count)
                XCTAssertEqual(places.reduce(CGRect.null) { $0.union($1) }, area)
                XCTAssertEqual(one.borders(in: area, gap: 2, least: 50).count, count - 1)
            }
        }
    }

    func testABorderIsDragged() {
        var one = Arrangement.beside(3)
        let border = one.borders(in: area, gap: 2, least: 50)[0]
        one.drag(border, to: CGPoint(x: 81, y: 100), in: area, gap: 2, least: 50)
        let after = places(one)
        XCTAssertEqual(after[0].width, 80, accuracy: 1)
        XCTAssertEqual(after[2].width, places(.beside(3))[2].width, accuracy: 1)
        // No pane becomes too narrow.
        one.drag(border, to: CGPoint(x: 0, y: 100), in: area, gap: 2, least: 50)
        XCTAssertEqual(places(one)[0].width, 50, accuracy: 1)
        one.even(border)
        XCTAssertEqual(places(one)[0].width, places(one)[1].width, accuracy: 1)
    }

    func testPanesComeAndGo() {
        var one = Arrangement()
        one.addPane()
        XCTAssertTrue(one.looksLike(.beside(3)))
        one.removePane(0)
        XCTAssertTrue(one.looksLike(.beside(2)))
        one.turn()
        XCTAssertTrue(one.looksLike(.stacked(2)))
        // The new one joins the last row if that has several already.
        one = .init(stacked: true, [1, 2])
        one.addPane()
        XCTAssertTrue(one.looksLike(.init(stacked: true, [1, 3])))
        one.addPane()
        XCTAssertEqual(one.count, Arrangement.most)
        one.removePane(0)
        XCTAssertTrue(one.looksLike(.init(stacked: true, [3])))
    }

    func testItIsKeptAndNonsenseIsNot() throws {
        var one = Arrangement.init([1, 2])
        one.drag(
            one.borders(in: area, gap: 2, least: 50)[0], to: CGPoint(x: 100, y: 0), in: area, gap: 2,
            least: 50)
        let kept = try JSONDecoder().decode(Arrangement.self, from: JSONEncoder().encode(one))
        XCTAssertEqual(kept, one)
        for text in [
            "{}", #"{"groups":[]}"#, #"{"groups":[{"panes":[1,1,1,1,1]}]}"#, #"{"groups":[{"panes":[]}]}"#,
            #"{"groups":[{"share":-1,"panes":[1]}]}"#, #"{"groups":7}"#,
        ] {
            XCTAssertEqual(try JSONDecoder().decode(Arrangement.self, from: Data(text.utf8)), Arrangement())
        }
    }
}
