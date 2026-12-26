// The windows of a process as macOS knows them. Needs no right to record the screen, for it asks for no picture and no title.
import CoreGraphics
import Foundation

let pid = Int(CommandLine.arguments[1])!
let all = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] ?? []
for w in all where w[kCGWindowOwnerPID as String] as? Int == pid {
  let b = w[kCGWindowBounds as String] as? [String: Any] ?? [:]
  let n = { (k: String) in Int((b[k] as? NSNumber)?.doubleValue ?? 0) }
  print("layer \(w[kCGWindowLayer as String] ?? "?") \(n("Width"))x\(n("Height"))")
}
