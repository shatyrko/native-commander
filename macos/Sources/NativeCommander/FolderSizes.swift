import Foundation

/// How large the folders in the list of a pane are.
extension Pane {
    var canCountSizes: Bool {
        guard let listing = table.listing else { return false }
        return listing.totalFolders > 0 && archive.isEmpty
    }

    /// The selected folders, or all as long as only one row is selected, which is just the cursor.
    func countSizes() {
        guard canCountSizes, let listing = table.listing else { return }
        let chosen = listing.marks.count > 1 ? listing.chosen.filter(isCountable) : []
        let all = (0..<listing.count).compactMap { listing[$0]?.id }
        let folders = (chosen.isEmpty ? all.filter(isCountable) : chosen).map(listing.path(of:))
        countSizes(of: folders, otherDisks: !chosen.isEmpty, .everywhere)
    }

    private func isCountable(_ id: UInt32) -> Bool {
        guard let listing = table.listing else { return false }
        return listing.entry(id)?.kind == .folder && !listing.isPacked(id)
    }

    private func countSizes(of folders: [String], otherDisks: Bool, _ reach: FolderDigest.Reach) {
        sizes = nil
        guard !folders.isEmpty else { return table.sizesChanged(counted: []) }
        let digest = FolderDigest(folder, reach, .init(folders: folders, otherDisks: otherDisks))
        let counted = Set(folders)
        digest.onProgress = { [weak self, weak digest] in
            guard let self, let digest, sizes === digest, let listing = table.listing else { return }
            let isNew = digest.take(into: listing)
            guard isNew || digest.isDone else { return }
            table.sizesChanged(counted: digest.isDone ? [] : counted)
            updateCount()
            if digest.isDone, areSizesWantedAgain { countNewSizes() }
        }
        sizes = digest
        table.sizesChanged(counted: counted)
    }

    /// All folders whose size is not known yet, if the person wants that everywhere.
    func countNewSizes() {
        guard areSizesCounted, canCountSizes, !showsFound, let listing = table.listing else { return }
        areSizesWantedAgain = sizes?.isDone == false
        guard !areSizesWantedAgain else { return }
        let new = (0..<listing.count).compactMap { listing[$0] }
            .filter { $0.kind == .folder && $0.size == nil }.map { listing.path(of: $0.id) }
        if !new.isEmpty { countSizes(of: new, otherDisks: false, .notFar) }
    }
}
