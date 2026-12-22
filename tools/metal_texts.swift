// Compiles the Metal text of every entry of the shader containers given, as
// Maul RHI's driver does when something first draws with one: the cook writes
// that text on Linux, where nothing can tell whether Metal takes it. Every
// entry refused is said with its container, its name and the compiler's own
// words, and one refused ends this with 1. Nothing is drawn, and warnings are
// left out. docs/operations/checks.md says when CI runs it.
//
//   swift tools/metal_texts.swift <container>...
import Foundation
import Metal

struct Entry {
    let container: String
    let name: String
    let text: String
}

/// The container's entries with their Metal text; none where its bytes are
/// not laid out as third_party/maul-rhi/tools/mrhi_container.py writes them.
func entries(of path: String) -> [Entry]? {
    guard let file = FileManager.default.contents(atPath: path) else { return nil }
    let bytes = [UInt8](file)
    func number(_ at: Int, _ width: Int) -> Int? {
        guard at >= 0, at <= bytes.count - width else { return nil }
        var value: UInt64 = 0
        for index in 0..<width { value |= UInt64(bytes[at + index]) << UInt64(8 * index) }
        return Int(exactly: value)
    }
    // Section kinds: the names, the entries, the Metal map, the Metal text.
    let names = 2, records = 3, map = 11, texts = 12
    let head = 64, row = 24, record = 48, mapHead = 8, mapRecord = 16
    guard bytes.starts(with: Array("MRSC".utf8)), let count = number(48, 4) else { return nil }
    var sections: [Int: Range<Int>] = [:]
    for index in 0..<count {
        let at = head + row * index
        guard let kind = number(at, 4), let from = number(at + 8, 8), let length = number(at + 16, 8),
            from <= bytes.count, length <= bytes.count - from
        else { return nil }
        sections[kind] = from..<(from + length)
    }
    guard let named = sections[names], let held = sections[records], let mapped = sections[map],
        let text = sections[texts], held.count % record == 0, !held.isEmpty
    else { return nil }
    func piece(_ section: Range<Int>, _ offset: Int?, _ length: Int?) -> String? {
        guard let offset, let length, length > 0, offset <= section.count, length <= section.count - offset
        else { return nil }
        return String(bytes: bytes[(section.lowerBound + offset)..<(section.lowerBound + offset + length)], encoding: .utf8)
    }
    var found: [Entry] = []
    for index in 0..<(held.count / record) {
        let entry = held.lowerBound + record * index
        let place = mapped.lowerBound + mapHead + mapRecord * index
        guard let name = piece(named, number(entry + 4, 4), number(entry + 8, 4)),
            let source = piece(text, number(place, 4), number(place + 4, 4))
        else { return nil }
        found.append(Entry(container: path, name: name, text: source))
    }
    return found
}

/// The driver's own options (third_party/maul-rhi/src/metal_pipeline.m).
func options() -> MTLCompileOptions {
    let made = MTLCompileOptions()
    if #available(macOS 15.0, *) {
        made.mathMode = .safe
        made.mathFloatingPointFunctions = .precise
    } else {
        made.fastMathEnabled = false
    }
    return made
}

let paths = Array(CommandLine.arguments.dropFirst())
guard !paths.isEmpty else {
    print("usage: metal_texts.swift <container>...")
    exit(2)
}
guard let device = MTLCreateSystemDefaultDevice() else {
    print("metal_texts: this machine has no Metal device to compile for")
    exit(1)
}
var all: [Entry] = []
var refused = 0
for path in paths {
    if let found = entries(of: path) {
        all += found
    } else {
        print("\(path): not a container with Metal text")
        refused += 1
    }
}
let began = Date()
let lock = NSLock()
var said: [(Int, String)] = []
DispatchQueue.concurrentPerform(iterations: all.count) { index in
    let entry = all[index]
    do {
        _ = try device.makeLibrary(source: entry.text, options: options())
    } catch {
        let words = "\(entry.container): \(entry.name): \(error.localizedDescription)"
        lock.lock()
        said.append((index, words))
        lock.unlock()
    }
}
for (_, words) in said.sorted(by: { $0.0 < $1.0 }) { print(words) }
refused += said.count
print("metal_texts: \(all.count) entries of \(paths.count) containers in "
    + "\(String(format: "%.1f", Date().timeIntervalSince(began))) s, \(refused) refused")
exit(refused == 0 ? 0 : 1)
