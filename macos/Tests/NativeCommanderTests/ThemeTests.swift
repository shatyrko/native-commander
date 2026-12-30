import AppKit
import CNativeCommander
import XCTest

@testable import NativeCommander

@MainActor
final class ThemeTests: WindowTestCase {
    override func tearDown() async throws {
        try await super.tearDown()
        Looks.shared.use(Settings())
    }

    /// What a color is in this appearance, on that ground.
    private func seen(_ color: NSColor, on ground: RGB = 0, _ name: NSAppearance.Name) -> RGB {
        var result: RGB = 0
        NSAppearance(named: name)!.performAsCurrentDrawingAppearance {
            result = TerminalColors.rgb(color, on: ground)
        }
        return result
    }

    /// How far two colors are from each other, from 0 to 255.
    private func distance(_ one: RGB, _ other: RGB) -> Int {
        [16, 8, 0].map { abs(Int(one >> $0 & 0xff) - Int(other >> $0 & 0xff)) }.max()!
    }

    /// The color of one point of a view, as it is drawn.
    private func drawn(_ view: NSView, _ x: CGFloat, _ y: CGFloat) throws -> RGB {
        let picture = try XCTUnwrap(view.bitmapImageRepForCachingDisplay(in: view.bounds))
        view.cacheDisplay(in: view.bounds, to: picture)
        let scale = CGFloat(picture.pixelsWide) / view.bounds.width
        let color = try XCTUnwrap(picture.colorAt(x: Int(x * scale), y: Int(y * scale)))
        return TerminalColors.rgb(color)
    }

    func testAllThemesCanBeRead() {
        XCTAssertEqual(Theme.all.count, 9)
        XCTAssertEqual(Set(Theme.all.map(\.name)).count, 9)
        for theme in Theme.all {
            let look = Look(theme: theme)
            for name in [NSAppearance.Name.aqua, .darkAqua] {
                let what = "\(theme.name) \(name.rawValue)"
                let ground = seen(look.ground, name)
                func contrast(_ color: NSColor, on ground: RGB) -> CGFloat {
                    TerminalColors.contrast(seen(color, on: ground, name), ground)
                }
                XCTAssertGreaterThan(contrast(look.text, on: ground), 5.5, what)
                XCTAssertGreaterThan(contrast(look.second, on: ground), 3.2, what)
                XCTAssertGreaterThan(contrast(look.onSelection, on: seen(look.selection, name)), 4.5, what)
                XCTAssertGreaterThan(TerminalColors.contrast(seen(look.selection, name), ground), 1.3, what)
                XCTAssertGreaterThan(contrast(look.accent, on: ground), 3, what)
                XCTAssertEqual(ground, theme.shades(isDark: name == .darkAqua).pane, what)
                XCTAssertEqual(theme.dark.named.count, 16)
                XCTAssertEqual(theme.light.named.count, 16)
            }
        }
    }

    func testAThemeColorsTheWindow() async throws {
        store.settings.mode = .dark
        window.layoutIfNeeded()
        let usual = try drawn(controller.active.view, 40, 300)
        let nord = try XCTUnwrap(Theme.named("Nord"))
        XCTAssertGreaterThan(distance(usual, nord.dark.pane), 8)
        let header = list.tableView.headerView

        store.settings.theme = "Nord"
        XCTAssertEqual(Look.now.theme?.name, "Nord")
        XCTAssertEqual(seen(window.backgroundColor, .darkAqua), nord.dark.window)
        window.layoutIfNeeded()
        for (name, view) in [
            ("pane", controller.active.view as NSView), ("scroll", list.tableView.enclosingScrollView!),
            ("clip", list.tableView.enclosingScrollView!.contentView), ("table", list.tableView),
        ] {
            let color = try drawn(view, 40, view.bounds.height - 40)
            print("GROUND", name, view.bounds, view.wantsUpdateLayer, view.isOpaque, String(color, radix: 16))
        }
        // The ground of the pane, below the files. The stripes are only a breath lighter.
        XCTAssertLessThan(distance(try drawn(controller.active.view, 40, 300), nord.dark.pane), 12)
        XCTAssertNotIdentical(list.tableView.headerView, header)
        XCTAssertNotNil(list.tableView.stripes)
        // The same theme has two sides.
        store.settings.mode = .light
        window.layoutIfNeeded()
        XCTAssertLessThan(distance(try drawn(controller.active.view, 40, 300), nord.light.pane), 12)

        store.settings.striped = false
        XCTAssertNil(list.tableView.stripes)
        // The row under the cursor has the color of the theme.
        list.setCursor("two.txt")
        controller.active.takeKeys()
        let row = try XCTUnwrap(
            list.tableView.rowView(atRow: list.tableView.selectedRow, makeIfNecessary: true))
        row.isEmphasized = true
        let selected = try drawn(row, row.bounds.width - 3, row.bounds.midY)
        XCTAssertLessThan(distance(selected, seen(Look.now.selection, .aqua)), 12)

        // Back to macOS, with nothing left of the theme.
        store.settings.striped = true
        store.settings.theme = ""
        store.settings.mode = .dark
        XCTAssertIdentical(list.tableView.headerView, header)
        XCTAssertNil(list.tableView.stripes)
        XCTAssertTrue(list.tableView.usesAlternatingRowBackgroundColors)
        window.layoutIfNeeded()
        XCTAssertLessThan(distance(try drawn(controller.active.view, 40, 300), usual), 12)
    }

    func testEveryViewHasTheTheme() async throws {
        store.settings.theme = "Dracula"
        for command in ["view.icons", "view.columns", "view.preview", "view.list"] {
            XCTAssertTrue(controller.commands.run(command))
            try await opened()
            window.displayIfNeeded()
        }
        XCTAssertNotNil(controller.active.table.tableView.headerView)
        controller.showShelf(true)
        XCTAssertTrue(controller.commands.run("view.inspector"))
        window.displayIfNeeded()
        // A pane that comes later has it, too.
        XCTAssertTrue(controller.commands.run("pane.add"))
        try await opened()
        XCTAssertTrue(controller.panes.allSatisfy { $0.table.tableView.stripes != nil })
    }

    func testTheAccentCanBeTheOneOfTheSystem() {
        store.settings.theme = "Dracula"
        let own = seen(Look.now.accent, .darkAqua)
        XCTAssertEqual(own, Theme.named("Dracula")?.dark.accent)
        store.settings.accentOfSystem = true
        XCTAssertEqual(seen(Look.now.accent, .darkAqua), seen(.controlAccentColor, .darkAqua))
    }

    func testAnUnknownThemeIsTheLookOfTheSystem() {
        store.settings.theme = "Something Else"
        XCTAssertNil(Look.now.theme)
        XCTAssertEqual(window.backgroundColor, .windowBackgroundColor)
    }

    func testTheTerminalHasTheColorsOfTheTheme() {
        for theme in Theme.all {
            let look = Look(theme: theme)
            for name in [NSAppearance.Name.aqua, .darkAqua] {
                var palette = NcPalette()
                NSAppearance(named: name)!.performAsCurrentDrawingAppearance {
                    palette = TerminalColors.palette(look, isDark: name == .darkAqua)
                }
                let what = "\(theme.name) \(name.rawValue)"
                XCTAssertEqual(palette.background, theme.shades(isDark: name == .darkAqua).side, what)
                XCTAssertGreaterThan(TerminalColors.contrast(palette.foreground, palette.background), 5, what)
                let named = withUnsafeBytes(of: palette.named) { Array($0.bindMemory(to: RGB.self)) }
                for (index, color) in named.enumerated() where index > 0 {
                    XCTAssertGreaterThanOrEqual(
                        TerminalColors.contrast(color, palette.background), index == 8 ? 3 : 3.8,
                        "\(what) \(index)")
                }
            }
        }
    }

    func testTheToolbarOffersEveryCommandOnce() throws {
        let bar = try XCTUnwrap(window.toolbar)
        let offered = controller.toolbarAllowedItemIdentifiers(bar)
        XCTAssertEqual(Set(offered).count, offered.filter { $0 != .space && $0 != .flexibleSpace }.count + 2)
        XCTAssertTrue(Set(controller.toolbarDefaultItemIdentifiers(bar)).isSubset(of: offered))
        for item in offered where !item.rawValue.hasPrefix("NS") {
            let made = controller.toolbar(bar, itemForItemIdentifier: item, willBeInsertedIntoToolbar: false)
            XCTAssertNotNil(made, item.rawValue)
        }
    }
}
