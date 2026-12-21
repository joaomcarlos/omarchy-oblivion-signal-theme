// Oblivion Tab5 host for macOS. Captures system audio with a Core Audio
// process tap, computes the 48 rail bands, reads and controls Spotify through
// AppleScript, and streams the same USB protocol as tab5/feed.py.
import Accelerate
import AppKit
import AudioToolbox
import CoreAudio
import Darwin
import Foundation

let bandCount = 48
let fftSize = 2048
let frameRate = 30.0
let minFreq = 50.0
let maxFreq = 10000.0

let arguments = CommandLine.arguments
let selfTest = arguments.contains("--selftest")
let noAudio = arguments.contains("--no-audio")
let noSpotify = arguments.contains("--no-spotify")
var explicitPort: String?
if let index = arguments.firstIndex(of: "--port"), index + 1 < arguments.count {
    explicitPort = arguments[index + 1]
} else if let argument = arguments.dropFirst().first(where: { !$0.hasPrefix("--") }) {
    explicitPort = argument
}

func log(_ message: String) {
    print(message)
    fflush(stdout)
}

func logError(_ message: String) {
    fputs("oblivion-tab5: \(message)\n", stderr)
    fflush(stderr)
}

// MARK: - Audio capture

final class SampleBuffer {
    private var samples = [Float](repeating: 0, count: 8192)
    private var writeIndex = 0
    private let lock = NSLock()

    func append(_ list: UnsafeMutableAudioBufferListPointer) {
        lock.lock()
        defer { lock.unlock() }
        let total = samples.count
        if list.count >= 2 && list[0].mNumberChannels == 1 && list[1].mNumberChannels == 1 {
            guard let left = list[0].mData?.assumingMemoryBound(to: Float.self),
                  let right = list[1].mData?.assumingMemoryBound(to: Float.self) else { return }
            let frames = min(Int(list[0].mDataByteSize) / 4, Int(list[1].mDataByteSize) / 4, total)
            for i in 0..<frames {
                samples[(writeIndex + i) % total] = (left[i] + right[i]) * 0.5
            }
            writeIndex = (writeIndex + frames) % total
            return
        }
        guard list.count >= 1, let data = list[0].mData else { return }
        let channels = max(1, Int(list[0].mNumberChannels))
        let frames = min(Int(list[0].mDataByteSize) / (4 * channels), total)
        let pointer = data.assumingMemoryBound(to: Float.self)
        if channels == 1 {
            for i in 0..<frames {
                samples[(writeIndex + i) % total] = pointer[i]
            }
        } else {
            for i in 0..<frames {
                var sum: Float = 0
                for channel in 0..<channels {
                    sum += pointer[i * channels + channel]
                }
                samples[(writeIndex + i) % total] = sum / Float(channels)
            }
        }
        writeIndex = (writeIndex + frames) % total
    }

    func snapshot(_ output: inout [Float], count: Int) {
        lock.lock()
        defer { lock.unlock() }
        let total = samples.count
        var start = (writeIndex - count) % total
        if start < 0 { start += total }
        for i in 0..<count {
            output[i] = samples[(start + i) % total]
        }
    }

    func maxAbs() -> Float {
        lock.lock()
        defer { lock.unlock() }
        var value: Float = 0
        for sample in samples {
            let magnitude = abs(sample)
            if magnitude > value { value = magnitude }
        }
        return value
    }
}

final class Analyzer {
    let log2n: vDSP_Length
    let setup: FFTSetup
    let window: [Float]
    var windowed = [Float](repeating: 0, count: fftSize)
    var real = [Float](repeating: 0, count: fftSize / 2)
    var imag = [Float](repeating: 0, count: fftSize / 2)
    var magnitudes = [Float](repeating: 0, count: fftSize / 2)
    var bandLo = [Int](repeating: 0, count: bandCount)
    var bandHi = [Int](repeating: 1, count: bandCount)
    var peak: Float = 1e-4

    init(sampleRate: Double) {
        log2n = vDSP_Length(log2(Float(fftSize)))
        setup = vDSP_create_fftsetup(log2n, FFTRadix(kFFTRadix2))!
        window = vDSP.window(ofType: Float.self, usingSequence: .hanningDenormalized,
                             count: fftSize, isHalfWindow: false)
        let ratio = maxFreq / minFreq
        for i in 0..<bandCount {
            let f0 = minFreq * pow(ratio, Double(i) / Double(bandCount))
            let f1 = minFreq * pow(ratio, Double(i + 1) / Double(bandCount))
            var b0 = Int((f0 * Double(fftSize) / sampleRate).rounded())
            var b1 = Int((f1 * Double(fftSize) / sampleRate).rounded())
            b0 = max(1, min(fftSize / 2 - 1, b0))
            b1 = max(b0 + 1, min(fftSize / 2, b1))
            bandLo[i] = b0
            bandHi[i] = b1
        }
    }

    deinit {
        vDSP_destroy_fftsetup(setup)
    }

    func analyze(samples: [Float]) -> [Int] {
        vDSP_vmul(samples, 1, window, 1, &windowed, 1, vDSP_Length(fftSize))
        real.withUnsafeMutableBufferPointer { r in
            imag.withUnsafeMutableBufferPointer { im in
                windowed.withUnsafeBufferPointer { w in
                    let complex = UnsafeRawPointer(w.baseAddress!).assumingMemoryBound(to: DSPComplex.self)
                    var split = DSPSplitComplex(realp: r.baseAddress!, imagp: im.baseAddress!)
                    vDSP_ctoz(complex, 2, &split, 1, vDSP_Length(fftSize / 2))
                    vDSP_fft_zrip(setup, &split, 1, log2n, FFTDirection(FFT_FORWARD))
                    vDSP_zvabs(&split, 1, &magnitudes, 1, vDSP_Length(fftSize / 2))
                }
            }
        }
        var scale = Float(1.0 / Double(fftSize))
        vDSP_vsmul(magnitudes, 1, &scale, &magnitudes, 1, vDSP_Length(fftSize / 2))
        var raw = [Float](repeating: 0, count: bandCount)
        var maxValue: Float = 1e-6
        for i in 0..<bandCount {
            var sum: Float = 0
            let lo = bandLo[i], hi = bandHi[i]
            for bin in lo..<hi { sum += magnitudes[bin] }
            let value = sum / Float(hi - lo)
            raw[i] = value
            if value > maxValue { maxValue = value }
        }
        // Autosens: keep the strongest band near full scale with a slow release.
        peak = max(maxValue, peak * 0.9975)
        let gain = 1.0 / max(peak, 1e-5)
        var output = [Int](repeating: 0, count: bandCount)
        for i in 0..<bandCount {
            let value = min(1.0, max(0.0, raw[i] * gain))
            output[i] = Int((value * 1000.0).rounded())
        }
        return output
    }
}

enum CaptureError: Error, CustomStringConvertible {
    case message(String)

    var description: String {
        switch self {
        case .message(let text): return text
        }
    }
}

func defaultOutputDevice() -> AudioObjectID? {
    var device = AudioObjectID(kAudioObjectUnknown)
    var size = UInt32(MemoryLayout<AudioObjectID>.size)
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioHardwarePropertyDefaultOutputDevice,
        mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    let status = AudioObjectGetPropertyData(
        AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size, &device)
    return status == noErr && device != kAudioObjectUnknown ? device : nil
}

func deviceUID(_ device: AudioObjectID) -> String? {
    var uid: Unmanaged<CFString>?
    var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioDevicePropertyDeviceUID,
        mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    let status = AudioObjectGetPropertyData(device, &address, 0, nil, &size, &uid)
    guard status == noErr, let value = uid else { return nil }
    return value.takeRetainedValue() as String
}

func deviceSampleRate(_ device: AudioObjectID) -> Double? {
    var rate: Float64 = 0
    var size = UInt32(MemoryLayout<Float64>.size)
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioDevicePropertyNominalSampleRate,
        mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    let status = AudioObjectGetPropertyData(device, &address, 0, nil, &size, &rate)
    return status == noErr && rate > 0 ? rate : nil
}

final class Capture {
    let buffer: SampleBuffer
    var tapID = AudioObjectID(kAudioObjectUnknown)
    var aggregateID = AudioObjectID(kAudioObjectUnknown)
    var ioProcID: AudioDeviceIOProcID?
    var listener: AudioObjectPropertyListenerBlock?
    var sampleRate: Double = 48000
    var active = false
    private let lock = NSLock()
    private var restartRequested = false

    init(buffer: SampleBuffer) {
        self.buffer = buffer
    }

    func start() throws {
        guard let output = defaultOutputDevice(), let outputUID = deviceUID(output) else {
            throw CaptureError.message("no default audio output device")
        }
        let tapDescription = CATapDescription(stereoGlobalTapButExcludeProcesses: [])
        tapDescription.uuid = UUID()
        tapDescription.name = "Oblivion Tab5"
        tapDescription.isPrivate = true
        tapDescription.muteBehavior = .unmuted
        tapDescription.isExclusive = false
        tapDescription.isMono = false

        var tap = AudioObjectID(kAudioObjectUnknown)
        var status = AudioHardwareCreateProcessTap(tapDescription, &tap)
        guard status == noErr, tap != kAudioObjectUnknown else {
            throw CaptureError.message("could not create system audio tap (osStatus \(status)). Allow System Audio Recording for Oblivion Tab5 in System Settings > Privacy & Security.")
        }
        tapID = tap

        let aggregateDescription: [String: Any] = [
            kAudioAggregateDeviceNameKey as String: "Oblivion Tab5 Tap",
            kAudioAggregateDeviceUIDKey as String: "com.joaocarlos.oblivion-tab5.\(UUID().uuidString)",
            kAudioAggregateDeviceMainSubDeviceKey as String: outputUID,
            kAudioAggregateDeviceSubDeviceListKey as String: [[kAudioSubDeviceUIDKey as String: outputUID]],
            kAudioAggregateDeviceIsPrivateKey as String: true,
            kAudioAggregateDeviceIsStackedKey as String: false,
            kAudioAggregateDeviceTapAutoStartKey as String: false,
            kAudioAggregateDeviceTapListKey as String: [[
                kAudioSubTapUIDKey as String: tapDescription.uuid.uuidString,
                kAudioSubTapDriftCompensationKey as String: true,
            ]],
        ]
        var aggregate = AudioObjectID(kAudioObjectUnknown)
        status = AudioHardwareCreateAggregateDevice(aggregateDescription as CFDictionary, &aggregate)
        guard status == noErr, aggregate != kAudioObjectUnknown else {
            stop()
            throw CaptureError.message("could not create aggregate audio device (osStatus \(status))")
        }
        aggregateID = aggregate
        sampleRate = deviceSampleRate(aggregate) ?? 48000

        let buffer = self.buffer
        status = AudioDeviceCreateIOProcIDWithBlock(&ioProcID, aggregateID, nil) {
            _, inputData, _, _, _ in
            let list = UnsafeMutableAudioBufferListPointer(
                UnsafeMutablePointer(mutating: inputData))
            if list.count > 0 {
                buffer.append(list)
            }
        }
        guard status == noErr, ioProcID != nil else {
            stop()
            throw CaptureError.message("could not attach audio callback (osStatus \(status))")
        }
        status = AudioDeviceStart(aggregateID, ioProcID)
        guard status == noErr else {
            stop()
            throw CaptureError.message("could not start audio capture (osStatus \(status))")
        }
        active = true

        let listener: AudioObjectPropertyListenerBlock = { [weak self] _, _ in
            self?.requestRestart()
        }
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultOutputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        AudioObjectAddPropertyListenerBlock(
            AudioObjectID(kAudioObjectSystemObject), &address, DispatchQueue.global(), listener)
        self.listener = listener
    }

    func requestRestart() {
        lock.lock()
        if active { restartRequested = true }
        lock.unlock()
    }

    func takeRestartRequest() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        let value = restartRequested
        restartRequested = false
        return value
    }

    func stop() {
        active = false
        lock.lock()
        restartRequested = false
        lock.unlock()
        if let listener = listener {
            var address = AudioObjectPropertyAddress(
                mSelector: kAudioHardwarePropertyDefaultOutputDevice,
                mScope: kAudioObjectPropertyScopeGlobal,
                mElement: kAudioObjectPropertyElementMain)
            AudioObjectRemovePropertyListenerBlock(
                AudioObjectID(kAudioObjectSystemObject), &address, DispatchQueue.global(), listener)
            self.listener = nil
        }
        if let proc = ioProcID {
            AudioDeviceStop(aggregateID, proc)
            AudioDeviceDestroyIOProcID(aggregateID, proc)
            ioProcID = nil
        }
        if aggregateID != kAudioObjectUnknown {
            AudioHardwareDestroyAggregateDevice(aggregateID)
            aggregateID = kAudioObjectUnknown
        }
        if tapID != kAudioObjectUnknown {
            AudioHardwareDestroyProcessTap(tapID)
            tapID = kAudioObjectUnknown
        }
    }
}

// MARK: - USB serial

final class SerialPort {
    var fd: Int32 = -1
    var path: String?
    let explicitPath: String?
    private var pending = Data()

    init(explicitPath: String?) {
        self.explicitPath = explicitPath
    }

    private func discover() -> String? {
        let names = (try? FileManager.default.contentsOfDirectory(atPath: "/dev")) ?? []
        let prefixes = ["cu.usbmodem", "cu.usbserial", "cu.wchusbserial"]
        for prefix in prefixes {
            if let name = names.filter({ $0.hasPrefix(prefix) }).sorted().first {
                return "/dev/" + name
            }
        }
        return nil
    }

    func openPort() -> Bool {
        if fd >= 0 { return true }
        let candidate: String?
        if let explicit = explicitPath, FileManager.default.fileExists(atPath: explicit) {
            candidate = explicit
        } else {
            candidate = discover()
        }
        guard let port = candidate else { return false }
        let descriptor = Darwin.open(port, O_RDWR | O_NOCTTY | O_NONBLOCK)
        guard descriptor >= 0 else { return false }
        var settings = termios()
        if tcgetattr(descriptor, &settings) == 0 {
            cfmakeraw(&settings)
            cfsetspeed(&settings, speed_t(B115200))
            settings.c_cflag |= tcflag_t(CLOCAL | CREAD)
            tcsetattr(descriptor, TCSANOW, &settings)
            tcflush(descriptor, TCIOFLUSH)
        }
        fd = descriptor
        path = port
        pending.removeAll(keepingCapacity: true)
        log("connected to \(port)")
        return true
    }

    func closePort(reason: String? = nil) {
        if fd >= 0 {
            Darwin.close(fd)
            fd = -1
            if let reason = reason { log("disconnected from Tab5: \(reason)") }
            path = nil
            pending.removeAll(keepingCapacity: true)
        }
    }

    @discardableResult
    func write(_ line: String) -> Bool {
        guard fd >= 0 else { return false }
        let bytes = Array(line.utf8)
        var offset = 0
        while offset < bytes.count {
            let written = bytes.withUnsafeBytes { raw in
                Darwin.write(fd, raw.baseAddress! + offset, bytes.count - offset)
            }
            if written > 0 {
                offset += written
            } else if written < 0 && errno == EINTR {
                continue
            } else if written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) {
                usleep(1000)
            } else {
                let code = errno
                closePort(reason: String(cString: strerror(code)))
                return false
            }
        }
        return true
    }

    func readLines() -> [String] {
        guard fd >= 0 else { return [] }
        var descriptor = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
        let ready = poll(&descriptor, 1, 0)
        if ready > 0 {
            if (descriptor.revents & Int16(POLLIN)) != 0 {
                var chunk = [UInt8](repeating: 0, count: 1024)
                let count = chunk.withUnsafeMutableBytes { raw in
                    Darwin.read(fd, raw.baseAddress!, 1024)
                }
                if count > 0 {
                    pending.append(contentsOf: chunk[0..<count])
                } else if count == 0 {
                    closePort(reason: "port closed")
                    return []
                } else if errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR {
                    let code = errno
                    closePort(reason: String(cString: strerror(code)))
                    return []
                }
            }
            if (descriptor.revents & Int16(POLLHUP | POLLERR | POLLNVAL)) != 0 {
                closePort(reason: "port closed")
                return []
            }
        }
        var lines: [String] = []
        while let newline = pending.firstIndex(of: 0x0a) {
            let data = pending.subdata(in: pending.startIndex..<newline)
            pending.removeSubrange(pending.startIndex...newline)
            if let text = String(data: data, encoding: .utf8) {
                lines.append(text)
            }
        }
        if pending.count > 512 {
            pending.removeFirst(pending.count - 512)
        }
        return lines
    }
}

// MARK: - Spotify

final class SpotifyClient {
    private let queue = DispatchQueue(label: "com.joaocarlos.oblivion-tab5.spotify")
    private let lock = NSLock()
    private var packet = "M"
    private var started = false
    private var lastError: String?

    private let metadataScript = """
    tell application "Spotify"
        if player state is playing then
            set stateFlag to "1"
        else
            set stateFlag to "0"
        end if
        try
            set trackName to name of current track
            set trackArtist to artist of current track
        on error
            set trackName to ""
            set trackArtist to ""
        end try
        return stateFlag & tab & trackName & tab & trackArtist
    end tell
    """
    private let actionScripts: [String: String] = [
        "P": "tell application \"Spotify\" to previous track",
        "T": "tell application \"Spotify\" to playpause",
        "N": "tell application \"Spotify\" to next track",
    ]

    func start() {
        guard !started else { return }
        started = true
        queue.async { self.scheduleRefresh() }
    }

    func request(_ action: String) {
        guard let source = actionScripts[action] else { return }
        queue.async {
            _ = self.runScript(source)
            self.queue.asyncAfter(deadline: .now() + 0.15) { self.refresh() }
        }
    }

    func latestPacket() -> String {
        lock.lock()
        defer { lock.unlock() }
        return packet
    }

    private func scheduleRefresh() {
        refresh()
        queue.asyncAfter(deadline: .now() + 0.5) { self.scheduleRefresh() }
    }

    private func spotifyRunning() -> Bool {
        !NSRunningApplication.runningApplications(withBundleIdentifier: "com.spotify.client").isEmpty
    }

    private func clean(_ value: String) -> String {
        let collapsed = value.split(whereSeparator: { $0.isWhitespace }).joined(separator: " ")
        return String(collapsed.prefix(80))
    }

    private func setPacket(_ value: String) {
        lock.lock()
        packet = value
        lock.unlock()
    }

    private func refresh() {
        guard spotifyRunning() else {
            setPacket("M")
            return
        }
        guard let result = runScript(metadataScript) else {
            setPacket("M")
            return
        }
        let parts = result.split(separator: "\t", maxSplits: 2, omittingEmptySubsequences: false)
        guard parts.count == 3 else {
            setPacket("M")
            return
        }
        let playing = parts[0].trimmingCharacters(in: .whitespacesAndNewlines) == "1" ? "1" : "0"
        let title = clean(String(parts[1]))
        let artist = clean(String(parts[2]))
        setPacket("M\(playing)\t\(title.isEmpty ? "Spotify" : title)\t\(artist)")
    }

    private func runScript(_ source: String) -> String? {
        guard let script = NSAppleScript(source: source) else { return nil }
        var error: NSDictionary?
        let result = script.executeAndReturnError(&error)
        if let error = error {
            let message = (error[NSAppleScript.errorMessage] as? String) ?? "AppleScript failed"
            if lastError != message {
                lastError = message
                logError("Spotify AppleScript: \(message). Allow Oblivion Tab5 to control Spotify in System Settings > Privacy & Security > Automation.")
            }
            return nil
        }
        return result.stringValue
    }
}

// MARK: - Main

func spectrumLine(_ levels: [Int]) -> String {
    let hex = levels.map { level -> String in
        let scaled = min(255, max(0, Int((Double(level) * 0.255).rounded())))
        return String(format: "%02x", scaled)
    }.joined()
    return "F" + hex
}

func runSelfTest() {
    let analyzer = Analyzer(sampleRate: 48000)
    var samples = [Float](repeating: 0, count: fftSize)
    let frequency = 1000.0
    for i in 0..<fftSize {
        samples[i] = Float(0.5 * sin(2.0 * Double.pi * frequency * Double(i) / 48000.0))
    }
    let levels = analyzer.analyze(samples: samples)
    print(levels.map(String.init).joined(separator: ";"))
    let peakBand = levels.enumerated().max(by: { $0.element < $1.element })!.offset
    let center = minFreq * pow(maxFreq / minFreq, (Double(peakBand) + 0.5) / Double(bandCount))
    fputs("peak band \(peakBand + 1), center \(String(format: "%.0f", center)) Hz\n", stderr)
}

if selfTest {
    runSelfTest()
    exit(0)
}

signal(SIGPIPE, SIG_IGN)
signal(SIGTERM) { _ in exit(0) }
signal(SIGINT) { _ in exit(0) }

let buffer = SampleBuffer()
let serial = SerialPort(explicitPath: explicitPort)
let spotify = SpotifyClient()
var capture: Capture?
var analyzer: Analyzer?
var samples = [Float](repeating: 0, count: fftSize)
var audioStart = 0.0
var silenceChecked = true
var lastMeta = 0.0
var nextFrame = 0.0
let frameInterval = 1.0 / frameRate

log("Oblivion Tab5 host waiting for Tab5 USB port")

func nowSeconds() -> Double {
    Double(DispatchTime.now().uptimeNanoseconds) / 1_000_000_000.0
}

while true {
    if serial.fd < 0 {
        if capture != nil {
            capture?.stop()
            capture = nil
            analyzer = nil
        }
        if serial.openPort() {
            if !noSpotify { spotify.start() }
            if !noAudio {
                do {
                    let started = Capture(buffer: buffer)
                    try started.start()
                    capture = started
                    analyzer = Analyzer(sampleRate: started.sampleRate)
                    audioStart = nowSeconds()
                    silenceChecked = false
                    log("audio capture started at \(Int(started.sampleRate)) Hz")
                } catch {
                    let message = (error as? CaptureError)?.description ?? "\(error)"
                    logError(message)
                    serial.closePort()
                    usleep(2_000_000)
                }
            }
            nextFrame = nowSeconds()
            lastMeta = 0
        } else {
            usleep(500_000)
            continue
        }
    }

    for line in serial.readLines() {
        let message = line.trimmingCharacters(in: .whitespacesAndNewlines)
        if message == "P" || message == "T" || message == "N" {
            if !noSpotify { spotify.request(message) }
        } else if message.hasPrefix("FPS ") {
            log(message)
        }
    }

    if let activeCapture = capture, activeCapture.takeRestartRequest() {
        log("audio output changed; restarting capture")
        activeCapture.stop()
        capture = nil
        analyzer = nil
        silenceChecked = true
        continue
    }

    let nowFrame = nowSeconds()
    if nowFrame >= nextFrame {
        nextFrame += frameInterval
        if nextFrame < nowFrame { nextFrame = nowFrame + frameInterval }
        var levels = [Int](repeating: 0, count: bandCount)
        if let activeAnalyzer = analyzer, !noAudio {
            buffer.snapshot(&samples, count: fftSize)
            levels = activeAnalyzer.analyze(samples: samples)
        }
        if serial.fd >= 0 {
            serial.write(spectrumLine(levels) + "\n")
        }
        if !silenceChecked && !noAudio && capture != nil && nowFrame - audioStart > 6 {
            silenceChecked = true
            if buffer.maxAbs() < 1e-6 {
                logError("no system audio detected. If music is playing, allow System Audio Recording for Oblivion Tab5 in System Settings > Privacy & Security.")
            }
        }
    }

    if nowFrame - lastMeta >= 0.5 {
        lastMeta = nowFrame
        if serial.fd >= 0 && !noSpotify {
            serial.write(spotify.latestPacket() + "\n")
        }
    }

    usleep(5_000)
}
