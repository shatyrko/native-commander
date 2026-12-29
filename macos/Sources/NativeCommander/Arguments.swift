/// What the command line asks for.
struct Arguments {
    enum Mode: Equatable {
        case window
        case benchmark
        case screenshot(file: String)
        case help
    }

    struct Mistake: Error {
        let message: String
    }

    static let help = """
        Usage: NativeCommander [folder for the left pane [folder for the right pane]]

          --bench FOLDER      measure the window with this folder, print the result and quit
          --json              print the result as JSON
          --seconds NUMBER    how long --bench scrolls, twice (default 3)
          --screenshot FILE   save a picture of the filled window and quit
          --help              this text

        """

    private(set) var mode = Mode.window
    /// For the left pane and for the right one.
    private(set) var folders: [String] = []
    private(set) var json = false
    private(set) var seconds = 3.0

    init(_ words: some Sequence<String>) throws(Mistake) {
        var words = Array(words)[...]
        func value(_ name: String) throws(Mistake) -> String {
            guard let value = words.popFirst() else {
                throw Mistake(message: "\(name) needs a value")
            }
            return value
        }
        while let word = words.popFirst() {
            switch word {
            case "--bench":
                folders = [try value(word)]
                mode = .benchmark
            case "--screenshot":
                mode = .screenshot(file: try value(word))
            case "--seconds":
                guard let number = Double(try value(word)), (0.5...20).contains(number) else {
                    throw Mistake(message: "--seconds needs a number from 0.5 to 20")
                }
                seconds = number
            case "--json":
                json = true
            case "--help", "-h":
                mode = .help
            case _ where word.hasPrefix("--"):
                throw Mistake(message: "unknown option \(word)")
            case _ where folders.count < 2:
                folders.append(word)
            default:
                throw Mistake(message: "only two folders can be shown")
            }
        }
    }
}
