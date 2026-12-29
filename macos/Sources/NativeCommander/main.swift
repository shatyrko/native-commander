import AppKit

let sinceStart = Stopwatch()

// AppKit would take a folder on the command line for a document and complain that it cannot open it.
UserDefaults.standard.register(defaults: ["NSTreatUnknownArgumentsAsOpen": "NO"])

let arguments: Arguments
do {
    arguments = try Arguments(ProcessInfo.processInfo.arguments.dropFirst())
} catch {
    fail("\(error.message)\n\n\(Arguments.help)", code: 2)
}
if arguments.mode == .help {
    FileHandle.standardOutput.write(Data(Arguments.help.utf8))
    exit(0)
}

let app = NSApplication.shared
let delegate = AppDelegate(arguments: arguments, sinceStart: sinceStart)
app.delegate = delegate
// Without an app bundle around it, the program would otherwise get no menu bar and no keyboard focus.
app.setActivationPolicy(.regular)
app.run()
