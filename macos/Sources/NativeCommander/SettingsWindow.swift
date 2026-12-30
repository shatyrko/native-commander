import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// The settings, in the kind of window that macOS uses for them. Every change works at once.
@MainActor
final class SettingsWindow: NSWindowController {
    enum Page: Int {
        case general, looks, questions, terminal, keys
    }

    private let pages: NSTabViewController

    init(store: Store, commands: Commands) {
        let pages = NSTabViewController()
        self.pages = pages
        pages.tabStyle = .toolbar
        func add(_ title: String, _ symbol: String, _ view: some View) {
            let controller = NSHostingController(rootView: view)
            controller.sizingOptions = [.preferredContentSize]
            controller.title = title
            let item = NSTabViewItem(viewController: controller)
            item.label = title
            item.image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)
            pages.addTabViewItem(item)
        }
        add("General", "gearshape", GeneralPage(store: store))
        add("Appearance", "paintbrush", LooksPage(store: store))
        add("Confirmations", "checkmark.bubble", QuestionsPage(store: store))
        add("Terminal", "terminal", TerminalPage(store: store))
        add("Shortcuts", "keyboard", KeysPage(model: KeysModel(store: store, commands: commands)))
        let window = SideWindow(contentViewController: pages)
        window.styleMask = [.titled, .closable]
        window.toolbarStyle = .preference
        super.init(window: window)
        window.center()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    func open(_ page: Page) {
        pages.selectedTabViewItemIndex = page.rawValue
        showWindow(nil)
        window?.makeKeyAndOrderFront(nil)
    }
}

private struct GeneralPage: View {
    @Bindable var store: Store

    var body: some View {
        Form {
            Section {
                Toggle("Reopen last tabs at startup", isOn: $store.settings.restoreTabs)
                Toggle("Show hidden files", isOn: $store.settings.hiddenShown)
                Toggle(isOn: $store.settings.sizesCounted) {
                    Text("Always calculate folder sizes")
                    Text("Not on network disks. The command for it is in the File menu.")
                }
                Toggle("Show recent folders in the sidebar", isOn: $store.settings.recentShown)
                Toggle("Open archives like folders", isOn: $store.settings.archivesOpened)
                Toggle("Drop Zone at the edge while dragging", isOn: $store.settings.shelfAtEdge)
            }
            Section {
                Picker("Return key", selection: $store.settings.returnKey) {
                    Text("Opens the selected item").tag(Settings.ReturnKey.opens)
                    Text("Renames it, as in the Finder").tag(Settings.ReturnKey.renames)
                }
                LabeledContent("Editor for F4") {
                    HStack {
                        Text(
                            store.settings.editor.isEmpty
                                ? "The app of the file" : nameParts(nameOf(store.settings.editor)).base)
                        Button("Choose…", action: chooseEditor)
                        if !store.settings.editor.isEmpty {
                            Button("Reset") { store.settings.editor = "" }
                        }
                    }
                }
            }
            Section {
                Text("Settings, recent folders and the journal of the jobs are in \(shortPath(store.folder)).")
                    .font(.callout).foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped).frame(width: 520).fixedSize()
    }

    private func chooseEditor() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.application]
        panel.directoryURL = URL(fileURLWithPath: "/Applications")
        if panel.runModal() == .OK, let url = panel.url { store.settings.editor = Paths.of(url) }
    }
}

private struct LooksPage: View {
    @Bindable var store: Store

    var body: some View {
        Form {
            Section {
                Picker("Appearance", selection: $store.settings.mode) {
                    Text("System").tag(Settings.Mode.auto)
                    Text("Light").tag(Settings.Mode.light)
                    Text("Dark").tag(Settings.Mode.dark)
                }
                .pickerStyle(.segmented)
                Picker("Active pane", selection: $store.settings.paneStyle) {
                    Text("Outline").tag(Settings.PaneStyle.outline)
                    Text("Filled header").tag(Settings.PaneStyle.painted)
                }
                .pickerStyle(.segmented)
            }
            Section("Theme") {
                ThemeTiles(chosen: $store.settings.theme)
                Picker("Accent color", selection: $store.settings.accentOfSystem) {
                    Text("From the theme").tag(false)
                    Text("From macOS").tag(true)
                }
                .pickerStyle(.segmented)
                .disabled(Theme.named(store.settings.theme) == nil)
            }
            Section {
                LabeledContent("Text size") {
                    Stepper(
                        "\(Int(store.settings.textSize)) pt", value: $store.settings.textSize,
                        in: Settings.textSizes, step: 1)
                }
                Toggle("Striped rows", isOn: $store.settings.striped)
                Toggle(isOn: $store.settings.picturesShown) {
                    Text("Small pictures in the list")
                    Text("Photos and PDF files show what is in them.")
                }
                Toggle(isOn: $store.settings.readmeShown) {
                    Text("README below the files")
                    Text("In pale ink, if a small folder leaves room for it.")
                }
                Toggle("Always show tabs", isOn: $store.settings.tabStripAlways)
            }
        }
        .formStyle(.grouped).frame(width: 520).fixedSize()
    }
}

private struct QuestionsPage: View {
    @Bindable var store: Store

    var body: some View {
        Form {
            Toggle(isOn: $store.settings.askBeforeCopy) {
                Text("Ask before copying and moving")
                Text("Shows the destination, the size and the free space. Press F5 again to start.")
            }
            Toggle(isOn: $store.settings.askBeforeTrash) {
                Text("Ask before moving to the Trash")
                Text("Undo brings files back from the Trash.")
            }
            Picker(selection: $store.settings.checkCopies) {
                Text("Never").tag(Operations.Check.never)
                Text("When moving to another disk").tag(Operations.Check.moves)
                Text("Always").tag(Operations.Check.always)
            } label: {
                Text("Check copies")
                Text("Reads them back from the disk and compares them with the originals.")
            }
            Toggle(isOn: $store.settings.showDone) {
                Text("Show a message when something is done")
                Text("At the bottom of the window, with an Undo button.")
            }
        }
        .formStyle(.grouped).frame(width: 520).fixedSize()
    }
}

private struct TerminalPage: View {
    @Bindable var store: Store
    @State private var fonts: [String] = []

    var body: some View {
        Form {
            Section {
                TextField(
                    "Shell", text: $store.settings.terminalShell,
                    prompt: Text(ProcessInfo.processInfo.environment["SHELL"] ?? "/bin/zsh"))
                Text("A path such as /opt/homebrew/bin/fish. Empty for your own shell. Works for the next terminal.")
                    .font(.callout).foregroundStyle(.secondary)
            }
            Section {
                Picker("Font", selection: $store.settings.terminalFont) {
                    Text("System").tag("")
                    Divider()
                    ForEach(known, id: \.self) { Text($0).tag($0) }
                }
                LabeledContent("Text size") {
                    Stepper(
                        "\(Int(store.settings.terminalFontSize)) pt", value: $store.settings.terminalFontSize,
                        in: Settings.terminalFontSizes, step: 1)
                }
                Picker("Lines that can be scrolled back", selection: $store.settings.terminalHistory) {
                    ForEach([1000, 10_000, 100_000], id: \.self) { Text(Texts.count($0)).tag($0) }
                }
            }
            Section {
                Toggle(isOn: $store.settings.terminalOption) {
                    Text("Use Option as Meta key")
                    Text("For programs such as Emacs. Option then writes no special characters.")
                }
            }
        }
        .formStyle(.grouped).frame(width: 520).fixedSize()
        .onAppear { if fonts.isEmpty { fonts = Self.monospaced() } }
    }

    /// The chosen one is in the list, also if it was taken away from this Mac.
    private var known: [String] {
        let chosen = store.settings.terminalFont
        return chosen.isEmpty || fonts.contains(chosen) ? fonts : [chosen] + fonts
    }

    private static func monospaced() -> [String] {
        let names = NSFontManager.shared.availableFontNames(with: .fixedPitchFontMask) ?? []
        let families = Set(names.compactMap { NSFont(name: $0, size: 12)?.familyName })
        return families.filter { !$0.hasPrefix(".") }.sorted()
    }
}

// MARK: - Keys

/// The commands with their keys while a person changes them.
@MainActor
@Observable
final class KeysModel {
    let store: Store
    let commands: Commands
    /// The command that waits for a key, and which of its keys that will replace.
    private(set) var waiting: (id: String, index: Int)?
    private(set) var told = ""
    @ObservationIgnored private var monitor: Any?

    init(store: Store, commands: Commands) {
        self.store = store
        self.commands = commands
    }

    func keys(of command: Command) -> [Key] {
        store.settings.keys[command.id]?.compactMap(Key.init) ?? command.usualKeys
    }

    func isWaiting(_ command: Command, _ index: Int) -> Bool {
        waiting.map { $0.id == command.id && $0.index == index } ?? false
    }

    func wait(for command: Command, _ index: Int) {
        stop()
        waiting = (command.id, index)
        told = "Press the new shortcut. Esc cancels, Delete removes it."
        monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { [weak self] event in
            // The keys come on the main thread.
            MainActor.assumeIsolated { self?.pressed(event) }
            return nil
        }
    }

    func stop() {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        waiting = nil
        told = ""
    }

    private func pressed(_ event: NSEvent) {
        guard let (id, index) = waiting, let command = commands[id], let key = Key(event) else { return }
        stop()
        if key.text == "escape" { return }
        if key.text == "delete" {
            remove(command, index)
        } else {
            set(command, index, key)
        }
    }

    func remove(_ command: Command, _ index: Int) {
        var keys = keys(of: command)
        if keys.indices.contains(index) { keys.remove(at: index) }
        save(command, keys)
    }

    func set(_ command: Command, _ index: Int, _ key: Key) {
        // A key belongs to one command only.
        for other in commands.all where other.id != command.id && keys(of: other).contains(key) {
            save(other, keys(of: other).filter { $0 != key })
            told = "\(key.symbols) was taken from “\(other.title)”."
        }
        var new = keys(of: command).filter { $0 != key }
        if new.indices.contains(index) { new[index] = key } else { new.append(key) }
        save(command, new)
    }

    private func save(_ command: Command, _ keys: [Key]) {
        store.settings.keys[command.id] = keys == command.usualKeys ? nil : keys.map(\.text)
    }

    func reset() {
        stop()
        store.settings.keys = [:]
    }
}

private struct KeysPage: View {
    @State var model: KeysModel
    @State private var search = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                TextField("Search commands and shortcuts", text: $search).textFieldStyle(.roundedBorder)
                Button("Restore Defaults") { model.reset() }
            }
            List {
                ForEach(model.commands.groups.indices, id: \.self) { index in
                    let group = model.commands.groups[index]
                    let found = group.commands.compactMap { $0 }.filter(isFound)
                    if !found.isEmpty {
                        SwiftUI.Section(group.title) { ForEach(found, id: \.id) { row($0) } }
                    }
                }
            }
            .listStyle(.bordered)
            Text(model.told.isEmpty ? "Click a shortcut to change it, or + to add one." : model.told)
                .font(.callout).foregroundStyle(.secondary)
        }
        .padding(16)
        .frame(width: 560, height: 520)
        .onDisappear { model.stop() }
    }

    private func isFound(_ command: Command) -> Bool {
        search.isEmpty || command.title.localizedCaseInsensitiveContains(search)
            || model.keys(of: command).contains { $0.symbols.localizedCaseInsensitiveContains(search) }
    }

    private func row(_ command: Command) -> some View {
        let keys = model.keys(of: command)
        return HStack {
            Text(command.title)
            Spacer()
            ForEach(keys.indices, id: \.self) { index in
                Button(model.isWaiting(command, index) ? "…" : keys[index].symbols) {
                    model.wait(for: command, index)
                }
                .contextMenu { Button("Remove") { model.remove(command, index) } }
            }
            Button {
                model.wait(for: command, keys.count)
            } label: {
                Image(systemName: model.isWaiting(command, keys.count) ? "ellipsis" : "plus")
            }
            .buttonStyle(.borderless)
            .accessibilityLabel("Add a shortcut for \(command.title)")
        }
        .controlSize(.small)
    }
}
