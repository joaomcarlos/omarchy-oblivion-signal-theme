import Foundation

@_silgen_name("oblivion_encode_jpeg")
func oblivion_encode_jpeg(
    _ rgb: UnsafePointer<UInt8>,
    _ width: Int32,
    _ height: Int32,
    _ quality: Int32,
    _ output: UnsafeMutablePointer<UInt8>,
    _ capacity: UInt
) -> Int32

let width = 640
let height = 264
let frameBytes = width * height * 3

func applyReflection(_ input: inout Data) {
    input.withUnsafeMutableBytes { buffer in
        guard let bytes = buffer.baseAddress?.assumingMemoryBound(to: UInt8.self) else { return }
        let rowBytes = width * 3
        for row in 0..<51 {
            let source = bytes + (212 - row) * rowBytes
            let destination = bytes + (213 + row) * rowBytes
            for index in 0..<rowBytes {
                destination[index] = source[index] >> 1
            }
        }
    }
}

func encodeJPEG(_ raw: Data, pane: Int) -> Data? {
    var input = raw
    if pane == 1 || pane == 5 {
        applyReflection(&input)
    }
    guard input.count == frameBytes else { return nil }
    let qualities = pane == 1 || pane == 5 ? [40, 25, 15] : [62, 44, 32, 20]
    for (index, quality) in qualities.enumerated() {
        var output = Data(count: 24576)
        let length = input.withUnsafeBytes { source in
            output.withUnsafeMutableBytes { destination in
                guard let sourceAddress = source.baseAddress,
                      let destinationAddress = destination.baseAddress else { return 0 }
                return Int(oblivion_encode_jpeg(
                    sourceAddress.assumingMemoryBound(to: UInt8.self),
                    Int32(width), Int32(height), Int32(quality),
                    destinationAddress.assumingMemoryBound(to: UInt8.self),
                    UInt(destination.count)))
            }
        }
        guard length > 0 else { continue }
        output.removeSubrange(length..<output.count)
        if length <= (index == qualities.count - 1 ? 24576 : 10000) {
            return output
        }
    }
    return nil
}

struct Stats {
    var frames = 0
    var unique = 0
    var skipped = 0
    var encoded = 0
    var jpegBytes = 0
    var checksum: UInt64 = 0
}

func sampleChecksum(_ data: Data, initial: UInt64) -> UInt64 {
    var checksum = initial
    var index = 0
    while index < data.count {
        checksum = checksum &+ UInt64(data[index]) &+ UInt64(index & 255)
        index += 4096
    }
    return checksum
}

func runOnce(input: Data, pane: Int, mode: String) -> Stats {
    var stats = Stats()
    var lastRaw: Data?
    var offset = 0
    while offset + frameBytes <= input.count {
        let complete = input.subdata(in: offset..<(offset + frameBytes))
        stats.frames += 1
        offset += frameBytes
        if complete == lastRaw {
            stats.skipped += 1
            continue
        }
        lastRaw = complete
        stats.unique += 1
        if mode == "full" {
            if let jpeg = encodeJPEG(complete, pane: pane) {
                stats.encoded += 1
                stats.jpegBytes += jpeg.count
                stats.checksum = stats.checksum &+ UInt64(jpeg.count) &+ UInt64(jpeg[0]) &+ UInt64(jpeg[jpeg.count - 1])
            }
        } else if mode == "pre" {
            var processed = complete
            if pane == 1 || pane == 5 {
                applyReflection(&processed)
            }
            stats.encoded += 1
            stats.checksum = sampleChecksum(processed, initial: stats.checksum)
        } else {
            stats.encoded += 1
            stats.checksum = sampleChecksum(complete, initial: stats.checksum)
        }
    }
    return stats
}

func monotonicNanos() -> UInt64 {
    var value = timespec()
    clock_gettime(CLOCK_MONOTONIC, &value)
    return UInt64(value.tv_sec) * 1_000_000_000 + UInt64(value.tv_nsec)
}

let arguments = CommandLine.arguments
guard arguments.count >= 5 else {
    FileHandle.standardError.write("usage: bench-swift INPUT PANE REPETITIONS MODE\n".data(using: .utf8)!)
    exit(2)
}
let input = try Data(contentsOf: URL(fileURLWithPath: arguments[1]))
let pane = Int(arguments[2])!
let repetitions = Int(arguments[3])!
let mode = arguments[4]
for repetition in 0..<repetitions {
    let started = monotonicNanos()
    let stats = runOnce(input: input, pane: pane, mode: mode)
    let nanos = monotonicNanos() - started
    print("swift,\(pane),\(mode),\(repetition),\(stats.frames),\(stats.unique),\(stats.skipped),\(stats.encoded),\(stats.jpegBytes),\(nanos),\(stats.checksum)")
}
