import Foundation

/// Sizes, numbers and dates as macOS writes them, and the sentences about jobs.
@MainActor
enum Texts {
    static func size(_ bytes: UInt64) -> String {
        Int64(clamping: bytes).formatted(.byteCount(style: .file))
    }

    static func count(_ number: some BinaryInteger) -> String {
        Int64(clamping: number).formatted()
    }

    static func items(_ number: some BinaryInteger) -> String {
        number == 1 ? "1 item" : "\(count(number)) items"
    }

    static func files(_ number: some BinaryInteger) -> String {
        number == 1 ? "1 file" : "\(count(number)) files"
    }

    static func folders(_ number: some BinaryInteger) -> String {
        number == 1 ? "1 folder" : "\(count(number)) folders"
    }

    static func duration(_ seconds: UInt64) -> String {
        if seconds < 60 { return "\(max(1, seconds)) s" }
        if seconds < 3600 { return "\((seconds + 30) / 60) min" }
        let minutes = seconds % 3600 / 60
        return minutes == 0 ? "\(seconds / 3600) h" : "\(seconds / 3600) h \(minutes) min"
    }

    private static func what(_ items: UInt64, _ firstName: String) -> String {
        items == 1 ? "“\(firstName)”" : self.items(items)
    }

    static func title(of job: Operations.Job) -> String {
        title(job.kind, what(job.items, job.firstName), over: job.isOver)
    }

    static func title(of step: Operations.Step) -> String {
        if step.what.kind == .rename, step.what.items == 1, !step.newName.isEmpty {
            return "Renamed “\(step.what.firstName)” to “\(step.newName)”"
        }
        return title(step.what.kind, what(step.what.items, step.what.firstName), over: true)
    }

    private static func title(_ kind: Operations.JobKind, _ what: String, over: Bool) -> String {
        switch kind {
        case .copy: over ? "Copied \(what)" : "Copying \(what)"
        case .move: over ? "Moved \(what)" : "Moving \(what)"
        case .trash: over ? "Moved \(what) to the Trash" : "Moving \(what) to the Trash"
        case .delete: over ? "Deleted \(what)" : "Deleting \(what)"
        case .rename: over ? "Renamed \(what)" : "Renaming \(what)"
        case .makeFolder: over ? "Created folder \(what)" : "Creating folder \(what)"
        case .makeFile: over ? "Created file \(what)" : "Creating file \(what)"
        case .undo: over ? "Undone: \(what)" : "Undoing: \(what)"
        case .redo: over ? "Redone: \(what)" : "Redoing: \(what)"
        case .unpack: over ? "Extracted \(what)" : "Extracting \(what)"
        case .pack: over ? "Compressed \(what)" : "Compressing \(what)"
        case .writeFile: over ? "Created file \(what)" : "Creating file \(what)"
        case .mode: over ? "Changed permissions of \(what)" : "Changing permissions of \(what)"
        }
    }

    /// For the items Undo and Redo of the menu: "Move of “photo.jpg”".
    static func name(of label: Operations.Label) -> String {
        let what = what(label.items, label.firstName)
        return switch label.kind {
        case .copy: "Copy of \(what)"
        case .move: "Move of \(what)"
        case .trash: "Move of \(what) to Trash"
        case .delete: "Delete of \(what)"
        case .rename: "Rename of \(what)"
        case .makeFolder: "New Folder \(what)"
        case .makeFile: "New File \(what)"
        case .unpack: "Extraction of \(what)"
        case .pack: "Compression of \(what)"
        case .writeFile: "New File \(what)"
        case .mode: "Permissions of \(what)"
        case .undo, .redo: what
        }
    }

    /// "3 of 20 files · 1.2 GB of 4 GB · 120 MB/s · 2 min left"
    static func progress(of job: Operations.Job) -> String {
        var amount: [String] = []
        if job.files.total > 0 {
            amount.append("\(count(job.files.done)) of \(files(job.files.total))")
        }
        if job.bytes.total > 0 {
            amount.append("\(size(job.bytes.done)) of \(size(job.bytes.total))")
        }
        var result: [String] = []
        if job.files.total > 0 { result.append(files(job.files.done)) }
        if job.bytes.done > 0 { result.append(size(job.bytes.done)) }
        if job.files.skipped > 0 { result.append("\(count(job.files.skipped)) skipped") }
        if job.checked > 0 {
            result.append(job.checked == job.files.done ? "checked" : "\(count(job.checked)) checked")
        }

        let parts: [String]
        switch job.state {
        case .waiting:
            parts = [
                job.waitsFor.isEmpty
                    ? "Waiting" : "Waiting: \(job.waitsFor) is busy with another job"
            ]
        case .running where job.isCounting:
            parts = ["Counting: \(files(job.files.total)), \(size(job.bytes.total))"]
        case .running where job.isChecking:
            parts = ["Checking the copies"] + amount
        case .running:
            parts =
                amount + (job.speed > 0 ? ["\(size(job.speed))/s"] : [])
                + (job.secondsLeft.map { ["\(duration($0)) left"] } ?? [])
        case .paused:
            parts = ["Paused"] + amount
        case .finishing:
            parts = ["Writing to disk…"]
        case .needsAnswer:
            parts = [
                job.questions.count == 1
                    ? "One name is already taken, waiting for your answer"
                    : "\(count(job.questions.count)) names are already taken, waiting for your answers"
            ]
        case .done:
            parts = result.isEmpty ? ["Done"] : result
        case .doneWithFailures:
            let reason = job.failures.count == 1 ? ": \(job.failures[0].reason)" : ""
            parts = ["\(count(job.failureCount)) failed\(reason)"] + result
        case .cancelled:
            parts = ["Stopped"] + result
        case .away:
            parts =
                ["“\(job.waitsFor)” is not connected, the job continues when it is back"] + amount
        case .interrupted:
            parts = ["Interrupted when the program closed"] + amount
        }
        return parts.joined(separator: " · ")
    }

    /// What will not work, before the start.
    static func problems(of plan: Operations.Plan) -> [String] {
        let groups = Dictionary(grouping: plan.problems, by: \.kind)
        return groups.sorted { $0.key.rawValue < $1.key.rawValue }.map { kind, problems in
            let who =
                problems.count == 1
                ? "“\(nameOf(problems[0].path))”" : items(problems.count)
            return switch kind {
            case .intoItself: "\(who) cannot be copied into itself and will be skipped."
            case .alreadyThere: "\(who) is already there."
            case .nameNotPossible:
                "\(who) has a name that this disk does not allow and will be skipped."
            case .sameName: "\(who) will be renamed, because two items have the same name."
            case .unreadable: "\(who) cannot be read: no permission."
            case .tooLarge:
                "\(who) is too large for the file system of this disk and will be skipped."
            case .notAFile: "\(who) is not a regular file and will be skipped."
            case .missing: "\(who) no longer exists."
            case .noTrash: "This disk has no Trash: replaced files are deleted permanently."
            case .leadsOut: "\(who) leads out of the archive and will be skipped."
            case .locked: "\(who) needs a password."
            case .notAnArchive: "\(who) is not an archive or is damaged and will be skipped."
            }
        }
    }
}

// MARK: Paths. They are plain texts here: the file systems of macOS store names as text. The slashes are
// looked for among the bytes, because a letter can melt together with the slash before it.

private let slash = UInt8(ascii: "/")

func nameOf(_ path: String) -> String {
    guard path != "/", let last = path.utf8.lastIndex(of: slash) else { return path }
    return String(path[path.utf8.index(after: last)...])
}

func parentOf(_ path: String) -> String {
    guard let last = path.utf8.lastIndex(of: slash), last != path.startIndex else { return "/" }
    return String(path[..<last])
}

func joined(_ folder: String, _ inside: String) -> String {
    folder.utf8.last == slash ? folder + inside : folder + "/" + inside
}

/// `path` as seen from `folder`, or nothing if it is elsewhere.
func inside(of folder: String, _ path: String) -> String? {
    let start = joined(folder, "").utf8
    guard path.utf8.count > start.count, path.utf8.starts(with: start) else { return nil }
    return String(decoding: path.utf8.dropFirst(start.count), as: UTF8.self)
}

/// With ~ for the home folder.
func shortPath(_ path: String) -> String {
    (path as NSString).abbreviatingWithTildeInPath
}

/// What a person has typed as a path: with ~, or as seen from `folder`.
func typedPath(_ text: String, from folder: String) -> String {
    let text = (text.trimmingCharacters(in: .whitespacesAndNewlines) as NSString)
        .expandingTildeInPath
    let full = text.hasPrefix("/") ? text : joined(folder, text)
    // The function of the system for this would also take "/private" away, which gives another path.
    var parts: [Substring] = []
    for part in full.split(separator: "/") where part != "." {
        if part == ".." { _ = parts.popLast() } else { parts.append(part) }
    }
    return "/" + parts.joined(separator: "/")
}

/// "photo" and "jpg" of "photo.jpg". A dot at the beginning does not start an extension.
func nameParts(_ name: String) -> (base: String, ending: String) {
    guard let dot = name.lastIndex(of: "."), dot != name.startIndex else { return (name, "") }
    return (String(name[..<dot]), String(name[name.index(after: dot)...]))
}
