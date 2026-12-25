import Foundation

/// Where the game data is. See mobile/asset_pack/build_data.py for the file.
struct Game {
    struct Slice {
        let file: URL
        let offset: UInt64
        let size: UInt64
    }

    /// The archives by name.
    let archives: [String: Slice]
    /// The saves, and archives that replace those of the data file.
    let folder: URL

    static let documents = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    static let folder = documents.appendingPathComponent("MaitetsuLastRun", isDirectory: true)

    /// Any data file in the app's documents, whatever a browser made of its name,
    /// or one inside the app itself.
    static func find() -> Game? {
        let files = (try? FileManager.default.contentsOfDirectory(at: documents, includingPropertiesForKeys: nil)) ?? []
        var candidates = files.filter { $0.pathExtension.lowercased() == "dat" && $0.lastPathComponent.lowercased() != "patch.dat" }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
        if let packaged = Bundle.main.url(forResource: "MaitetsuLastRun", withExtension: "dat") {
            candidates.append(packaged)
        }
        for file in candidates {
            do {
                let game = Game(archives: try readIndex(file), folder: folder)
                guard game.archives["data.xp3"] != nil else { continue }
                try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                excludeFromBackup(file)
                return game
            } catch {
                Log.write("unusable data file \(file.lastPathComponent): \(error)")
            }
        }
        return nil
    }

    /// iCloud would store the gigabytes that the player can copy again.
    private static func excludeFromBackup(_ file: URL) {
        guard file.path.hasPrefix(documents.path) else { return }
        var file = file
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        try? file.setResourceValues(values)
    }

    enum DataError: Error { case notADataFile, damagedIndex, incomplete }

    static func readIndex(_ file: URL) throws -> [String: Slice] {
        let handle = try FileHandle(forReadingFrom: file)
        defer { try? handle.close() }
        let length = try handle.seekToEnd()
        try handle.seek(toOffset: 0)
        let head = try handle.read(upToCount: 12) ?? Data()
        guard head.count == 12, head.prefix(8) == Data("MTSUDAT1".utf8) else { throw DataError.notADataFile }
        let size = Int(head.little(at: 8, bytes: 4))
        guard (1...65536).contains(size) else { throw DataError.notADataFile }
        let index = try handle.read(upToCount: size) ?? Data()
        guard index.count == size else { throw DataError.incomplete }
        var archives: [String: Slice] = [:]
        var at = 0
        while at < size {
            guard at + 2 <= size else { throw DataError.damagedIndex }
            let nameLength = Int(index.little(at: at, bytes: 2))
            guard at + 2 + nameLength + 16 <= size else { throw DataError.damagedIndex }
            let name = String(decoding: index[(at + 2)..<(at + 2 + nameLength)], as: UTF8.self)
            at += 2 + nameLength
            let slice = Slice(file: file, offset: index.little(at: at, bytes: 8), size: index.little(at: at + 8, bytes: 8))
            at += 16
            // A copy that was cut off.
            guard slice.offset <= length, slice.size <= length - slice.offset else { throw DataError.incomplete }
            archives[name] = slice
        }
        return archives
    }
}

extension Data {
    /// An unsigned little endian number; self must start at index 0.
    func little(at offset: Int, bytes: Int) -> UInt64 {
        (0..<bytes).reduce(0) { $0 | UInt64(self[offset + $1]) << UInt64(8 * $1) }
    }
}
