// Oblivion Tab5 host for macOS. Captures system audio with a Core Audio
// process tap, computes the 48 rail bands, reads and controls Spotify through
// AppleScript, and streams the same USB protocol as tab5/feed.py.
import Accelerate
import AppKit
import AudioToolbox
import CoreAudio
import Darwin
import Foundation
import ImageIO

let bandCount = 48
let fftSize = 2048
let frameRate = 30.0
let minFreq = 50.0
let maxFreq = 10000.0

let arguments = CommandLine.arguments
let selfTest = arguments.contains("--selftest")
let noAudio = arguments.contains("--no-audio")
let noSpotify = arguments.contains("--no-spotify")
let noMedia = arguments.contains("--no-media")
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

    func append(_ list: UnsafeMutableAudioBufferListPointer, start: Int) {
        lock.lock()
        defer { lock.unlock() }
        let total = samples.count
        guard start < list.count else { return }
        if list.count - start >= 2 && list[start].mNumberChannels == 1 && list[start + 1].mNumberChannels == 1 {
            guard let left = list[start].mData?.assumingMemoryBound(to: Float.self),
                  let right = list[start + 1].mData?.assumingMemoryBound(to: Float.self) else { return }
            let frames = min(Int(list[start].mDataByteSize) / 4, Int(list[start + 1].mDataByteSize) / 4, total)
            for i in 0..<frames {
                samples[(writeIndex + i) % total] = (left[i] + right[i]) * 0.5
            }
            writeIndex = (writeIndex + frames) % total
            return
        }
        guard let data = list[start].mData else { return }
        let channels = max(1, Int(list[start].mNumberChannels))
        let frames = min(Int(list[start].mDataByteSize) / (4 * channels), total)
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

func audioProcessObjects() -> [AudioObjectID] {
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioHardwarePropertyProcessObjectList,
        mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    var size: UInt32 = 0
    guard AudioObjectGetPropertyDataSize(
        AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size) == noErr else { return [] }
    var ids = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
    guard AudioObjectGetPropertyData(
        AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size, &ids) == noErr else { return [] }
    return ids
}

func ownAudioProcessObject() -> AudioObjectID? {
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioHardwarePropertyTranslatePIDToProcessObject,
        mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    var input = getpid()
    var output = AudioObjectID(kAudioObjectUnknown)
    var size = UInt32(MemoryLayout<AudioObjectID>.size)
    let status = AudioObjectGetPropertyData(
        AudioObjectID(kAudioObjectSystemObject), &address,
        UInt32(MemoryLayout<pid_t>.size), &input,
        &size, &output)
    return status == noErr && output != kAudioObjectUnknown ? output : nil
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

func inputBufferCount(_ device: AudioObjectID) -> Int {
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioDevicePropertyStreamConfiguration,
        mScope: kAudioObjectPropertyScopeInput,
        mElement: kAudioObjectPropertyElementMain)
    var size: UInt32 = 0
    guard AudioObjectGetPropertyDataSize(device, &address, 0, nil, &size) == noErr, size > 0 else { return 0 }
    let raw = UnsafeMutableRawPointer.allocate(
        byteCount: Int(size), alignment: MemoryLayout<AudioBufferList>.alignment)
    defer { raw.deallocate() }
    guard AudioObjectGetPropertyData(device, &address, 0, nil, &size, raw) == noErr else { return 0 }
    return UnsafeMutableAudioBufferListPointer(raw.assumingMemoryBound(to: AudioBufferList.self)).count
}

final class Capture {
    let buffer: SampleBuffer
    var tapID = AudioObjectID(kAudioObjectUnknown)
    var aggregateID = AudioObjectID(kAudioObjectUnknown)
    var ioProcID: AudioDeviceIOProcID?
    var listener: AudioObjectPropertyListenerBlock?
    var sampleRate: Double = 48000
    var active = false
    var tappedProcesses = Set<AudioObjectID>()
    private let lock = NSLock()
    private var restartRequested = false

    init(buffer: SampleBuffer) {
        self.buffer = buffer
    }

    func start() throws {
        guard let output = defaultOutputDevice(), let outputUID = deviceUID(output) else {
            throw CaptureError.message("no default audio output device")
        }
        // Global taps stay silent with some third-party audio drivers.
        let own = ownAudioProcessObject()
        let targets = audioProcessObjects().filter { $0 != own }
        let tapDescription = CATapDescription(stereoMixdownOfProcesses: targets)
        tappedProcesses = Set(targets)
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
        let tapStart = inputBufferCount(output)
        status = AudioDeviceCreateIOProcIDWithBlock(&ioProcID, aggregateID, nil) {
            _, inputData, _, _, _ in
            let list = UnsafeMutableAudioBufferListPointer(
                UnsafeMutablePointer(mutating: inputData))
            buffer.append(list, start: tapStart)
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

    func hasUntappedProcesses() -> Bool {
        let own = ownAudioProcessObject()
        return audioProcessObjects().contains { $0 != own && !tappedProcesses.contains($0) }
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
        write(Data(line.utf8))
    }

    @discardableResult
    func write(_ data: Data) -> Bool {
        guard fd >= 0 else { return false }
        var offset = 0
        while offset < data.count {
            let written = data.withUnsafeBytes { raw in
                Darwin.write(fd, raw.baseAddress! + offset, data.count - offset)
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
    struct Snapshot: Equatable {
        let playing: Bool
        let title: String
        let artist: String
        let album: String
        let duration: TimeInterval
        let position: TimeInterval
    }

    private let queue = DispatchQueue(label: "com.joaocarlos.oblivion-tab5.spotify")
    private let lock = NSLock()
    private var packet = "M"
    private var snapshot: Snapshot?
    private var started = false
    private var lastError: String?
    private var refreshInFlight = false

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
            set trackAlbum to album of current track
            set trackDuration to duration of current track
        on error
            set trackName to ""
            set trackArtist to ""
            set trackAlbum to ""
            set trackDuration to 0
        end try
        return stateFlag & tab & trackName & tab & trackArtist & tab & trackAlbum & tab & (trackDuration as text) & tab & (player position as text)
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

    func latestSnapshot() -> Snapshot? {
        lock.lock()
        defer { lock.unlock() }
        return snapshot
    }

    private func scheduleRefresh() {
        queue.async {
            guard !self.refreshInFlight else { return }
            self.refreshInFlight = true
            DispatchQueue.global(qos: .utility).async {
                self.refresh()
                self.queue.async { self.refreshInFlight = false }
            }
        }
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
            // Preserve the last track through temporary Spotify relaunches.
            return
        }
        guard let result = runScript(metadataScript) else {
            return
        }
        let parts = result.split(separator: "\t", omittingEmptySubsequences: false)
        guard parts.count == 6 else {
            return
        }
        let playing = parts[0].trimmingCharacters(in: .whitespacesAndNewlines) == "1" ? "1" : "0"
        let title = clean(String(parts[1]))
        let artist = clean(String(parts[2]))
        let album = clean(String(parts[3]))
        let duration = Double(parts[4].replacingOccurrences(of: ",", with: ".")) ?? 0
        let position = Double(parts[5].replacingOccurrences(of: ",", with: ".")) ?? 0
        lock.lock()
        packet = "M\(playing)\t\(title.isEmpty ? "Spotify" : title)\t\(artist)"
        snapshot = Snapshot(playing: playing == "1", title: title, artist: artist, album: album,
                            duration: duration / 1000, position: position)
        lock.unlock()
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

// MARK: - Video and lyrics

final class MediaBridge {
    struct LyricLine {
        let at: TimeInterval
        let text: String
    }

    private static let videoPanes = Set([1, 2, 4, 5])
    private let worker = DispatchQueue(label: "com.joaocarlos.oblivion-tab5.media",
                                       qos: .userInitiated)
    private let lock = NSLock()
    private var pane = 0
    private var generation = 0
    private var key = ""
    private var lines: [LyricLine] = []
    private var lyricStatus = ""
    private var videoStatus = ""
    private var frame: Data?
    private var position = 0.0
    private var positionStamp = ProcessInfo.processInfo.systemUptime
    private var playing = false
    private var sourceStep = 0
    private var decoder: Process?

    func update(snapshot: SpotifyClient.Snapshot?, pane: Int) {
        lock.lock()
        let paneChanged = self.pane != pane
        self.pane = pane
        if paneChanged && !Self.videoPanes.contains(pane) {
            decoder?.terminate()
            decoder = nil
            frame = nil
            videoStatus = ""
        }
        lock.unlock()
        guard let snapshot = snapshot, !snapshot.title.isEmpty else { return }
        let newKey = [snapshot.title, snapshot.artist, snapshot.album, String(snapshot.duration)].joined(separator: "\0")
        lock.lock()
        position = snapshot.position
        positionStamp = ProcessInfo.processInfo.systemUptime
        playing = snapshot.playing
        let changed = key != newKey
        if changed {
            key = newKey
            generation += 1
            lines.removeAll()
            frame = nil
            lyricStatus = "Finding lyrics..."
            videoStatus = Self.videoPanes.contains(pane) ? "Finding video..." : ""
            decoder?.terminate()
            decoder = nil
            sourceStep = 0
            let token = generation
            lock.unlock()
            fetchLyrics(snapshot: snapshot, generation: token)
            if Self.videoPanes.contains(pane) {
                fetchVideo(snapshot: snapshot, generation: token, offset: 0)
            }
            return
        }
        let videoEnabled = Self.videoPanes.contains(pane)
        let startVideo = paneChanged && videoEnabled
        if startVideo {
            generation += 1
            videoStatus = "Finding video..."
        }
        let token = generation
        lock.unlock()
        if startVideo {
            fetchVideo(snapshot: snapshot, generation: token, offset: sourceStep)
        }
    }

    func switchSource(_ delta: Int) {
        lock.lock()
        sourceStep += delta
        generation += 1
        let token = generation
        decoder?.terminate()
        decoder = nil
        frame = nil
        videoStatus = "Finding video..."
        let validTrack = !key.isEmpty
        lock.unlock()
        guard validTrack, let snapshot = mediaSnapshot else { return }
        fetchVideo(snapshot: snapshot, generation: token, offset: sourceStep)
    }

    private var mediaSnapshot: SpotifyClient.Snapshot? {
        spotify.latestSnapshot()
    }

    func takeText() -> (status: String, caption: String, clearVideo: Bool) {
        lock.lock()
        defer { lock.unlock() }
        let elapsed = playing ? ProcessInfo.processInfo.systemUptime - positionStamp : 0
        let now = position + elapsed
        var caption = ""
        if let index = lines.lastIndex(where: { $0.at <= now }) {
            caption = lines[index].text
        }
        var status = Self.videoPanes.contains(pane) && frame == nil ? videoStatus : ""
        if Self.videoPanes.contains(pane) && frame == nil && status.isEmpty {
            status = lyricStatus.isEmpty ? caption : lyricStatus
            caption = ""
        } else if !Self.videoPanes.contains(pane) && caption.isEmpty {
            status = lyricStatus
        }
        return (status, caption, Self.videoPanes.contains(pane) && frame == nil)
    }

    func takeFrame() -> Data? {
        lock.lock()
        guard Self.videoPanes.contains(pane), let raw = frame else {
            lock.unlock()
            return nil
        }
        frame = nil
        let currentPane = pane
        lock.unlock()
        return encodeJPEG(raw, pane: currentPane)
    }

    private func encodeJPEG(_ raw: Data, pane: Int) -> Data? {
        let width = 640, height = 264
        var input = raw
        if pane == 1 || pane == 5 {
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
        guard input.count == width * height * 3,
              let provider = CGDataProvider(data: input as CFData),
              let image = CGImage(width: width, height: height,
                                  bitsPerComponent: 8, bitsPerPixel: 24,
                                  bytesPerRow: width * 3,
                                  space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.none.rawValue),
                                  provider: provider, decode: nil,
                                  shouldInterpolate: false, intent: .defaultIntent) else {
            return nil
        }
        let qualities = pane == 1 || pane == 5 ? [0.4, 0.25, 0.15] : [0.62, 0.44, 0.32, 0.2]
        for (index, quality) in qualities.enumerated() {
            let output = NSMutableData()
            guard let destination = CGImageDestinationCreateWithData(
                output, "public.jpeg" as CFString, 1, nil) else { continue }
            CGImageDestinationAddImage(destination, image, [
                kCGImageDestinationLossyCompressionQuality: quality,
            ] as CFDictionary)
            guard CGImageDestinationFinalize(destination) else { continue }
            let jpeg = output as Data
            if jpeg.count <= (index == qualities.count - 1 ? 24576 : 10000) {
                return jpeg
            }
        }
        return nil
    }

    func generationID() -> Int {
        lock.lock()
        defer { lock.unlock() }
        return generation
    }

    private func current(_ token: Int) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return generation == token
    }

    private func fetchLyrics(snapshot: SpotifyClient.Snapshot, generation token: Int) {
        worker.async {
            var components = URLComponents(string: "https://lrclib.net/api/get")
            components?.queryItems = [
                URLQueryItem(name: "track_name", value: snapshot.title),
                URLQueryItem(name: "artist_name", value: snapshot.artist),
                URLQueryItem(name: "album_name", value: snapshot.album),
                URLQueryItem(name: "duration", value: String(Int(snapshot.duration.rounded()))),
            ]
            guard let url = components?.url,
                  let data = self.output("/usr/bin/curl", [
                    "-fsSL", "--max-time", "8", url.absoluteString,
                  ]).data(using: .utf8),
                  let object = try? JSONSerialization.jsonObject(with: data),
                  let json = object as? [String: Any] else {
                if self.current(token) {
                    self.lock.lock()
                    self.lyricStatus = ""
                    self.lock.unlock()
                }
                return
            }
            let synced = json["syncedLyrics"] as? String ?? ""
            let expression = try! NSRegularExpression(
                pattern: #"\[(\d+):(\d+(?:\.\d+)?)\](.*)"#)
            var parsed: [LyricLine] = []
            for match in expression.matches(in: synced,
                                             range: NSRange(synced.startIndex..., in: synced)) {
                guard let minuteRange = Range(match.range(at: 1), in: synced),
                      let secondRange = Range(match.range(at: 2), in: synced),
                      let textRange = Range(match.range(at: 3), in: synced),
                      let minutes = Double(synced[minuteRange]),
                      let seconds = Double(synced[secondRange]) else { continue }
                let text = Self.panelText(String(synced[textRange])
                    .trimmingCharacters(in: .whitespacesAndNewlines))
                if !text.isEmpty {
                    parsed.append(LyricLine(at: minutes * 60 + seconds, text: text))
                }
            }
            guard self.current(token) else { return }
            self.lock.lock()
            self.lines = parsed.sorted { $0.at < $1.at }
            self.lyricStatus = ""
            self.lock.unlock()
        }
    }

    private func fetchVideo(snapshot: SpotifyClient.Snapshot, generation token: Int, offset: Int) {
        guard !noMedia, let ytDlp = Self.tool("yt-dlp"), let ffmpeg = Self.tool("ffmpeg") else {
            lock.lock()
            videoStatus = "Video requires yt-dlp and ffmpeg"
            lock.unlock()
            return
        }
        worker.async {
            let query = "\(snapshot.artist) \(snapshot.title) official music video"
            let listing = self.output(ytDlp, [
                "--ignore-config", "--no-cache-dir", "--no-playlist", "--socket-timeout", "8",
                "--flat-playlist",
                "-j", "ytsearch8:\(query)",
            ])
            let ids = listing.split(separator: "\n").compactMap { row -> String? in
                guard let data = String(row).data(using: .utf8),
                      let object = try? JSONSerialization.jsonObject(with: data),
                      let item = object as? [String: Any] else {
                    return nil
                }
                return item["id"] as? String
            }
            guard !ids.isEmpty, self.current(token) else {
                if self.current(token) {
                    self.lock.lock()
                    self.videoStatus = "Video unavailable"
                    self.lock.unlock()
                }
                return
            }
            let selected = ids[((offset % ids.count) + ids.count) % ids.count]
            let stream = self.output(ytDlp, [
                "--ignore-config", "--no-cache-dir", "--no-playlist", "--socket-timeout", "8",
                "--extractor-args", "youtube:player_client=visionos",
                "-f", "bv[height<=480][protocol=https]/b[protocol=https]",
                "-g", "https://www.youtube.com/watch?v=\(selected)",
            ]).trimmingCharacters(in: .whitespacesAndNewlines)
            guard stream.hasPrefix("https://"), self.current(token) else {
                if self.current(token) {
                    self.lock.lock()
                    self.videoStatus = "Video unavailable"
                    self.lock.unlock()
                }
                return
            }
            self.decodeVideo(ffmpeg: ffmpeg, url: stream, position: snapshot.position,
                             generation: token)
        }
    }

    private func decodeVideo(ffmpeg: String, url: String, position: TimeInterval,
                             generation token: Int) {
        let process = Process()
        let stdout = Pipe()
        process.executableURL = URL(fileURLWithPath: ffmpeg)
        process.arguments = [
            "-nostdin", "-loglevel", "error", "-rw_timeout", "8000000",
            "-ss", String(position), "-re", "-i", url, "-an", "-vf",
            "scale=640:264:force_original_aspect_ratio=decrease:force_divisible_by=2,"
                + "pad=640:264:(ow-iw)/2:(oh-ih)/2,fps=60",
            "-pix_fmt", "rgb24", "-f", "rawvideo", "pipe:1",
        ]
        process.standardOutput = stdout
        process.standardError = FileHandle.nullDevice
        lock.lock()
        decoder = process
        lock.unlock()
        do {
            try process.run()
        } catch {
            logError("video decoder: \(error)")
            return
        }
        let frameBytes = 640 * 264 * 3
        var rawFrame = Data(count: frameBytes)
        var offset = 0
        var lastRaw: Data?
        let descriptor = stdout.fileHandleForReading.fileDescriptor
        while current(token) && process.isRunning {
            let count = rawFrame.withUnsafeMutableBytes { raw in
                Darwin.read(descriptor, raw.baseAddress!.advanced(by: offset), frameBytes - offset)
            }
            if count == 0 { break }
            if count < 0 {
                if errno == EINTR { continue }
                break
            }
            offset += count
            guard offset == frameBytes else { continue }
            offset = 0
            let complete = rawFrame
            if complete == lastRaw { continue }
            lastRaw = complete
            lock.lock()
            frame = complete
            videoStatus = ""
            lock.unlock()
        }
        if current(token) {
            lock.lock()
            videoStatus = frame == nil ? "Video unavailable" : ""
            lock.unlock()
        }
    }

    private func output(_ path: String, _ arguments: [String]) -> String {
        let process = Process()
        let stdout = Pipe()
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = arguments
        process.standardOutput = stdout
        process.standardError = FileHandle.nullDevice
        guard (try? process.run()) != nil else { return "" }
        let data = stdout.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        return String(data: data, encoding: .utf8) ?? ""
    }

    private static func tool(_ name: String) -> String? {
        ["/opt/homebrew/bin/\(name)", "/usr/local/bin/\(name)", "/usr/bin/\(name)"]
            .first { FileManager.default.isExecutableFile(atPath: $0) }
    }

    private static func panelText(_ value: String) -> String {
        let replacements: [Character: String] = [
            "\u{00a0}": " ", "\u{2010}": "-", "\u{2011}": "-", "\u{2012}": "-",
            "\u{2013}": "-", "\u{2014}": "-", "\u{2018}": "'", "\u{2019}": "'",
            "\u{201c}": "\"", "\u{201d}": "\"", "\u{2026}": "...", "\u{00df}": "ss",
            "\u{00e6}": "ae", "\u{00c6}": "AE", "\u{00f8}": "o", "\u{00d8}": "O",
            "\u{0153}": "oe", "\u{0152}": "OE", "\u{0142}": "l", "\u{0141}": "L",
        ]
        var translated = ""
        for character in value {
            translated += replacements[character] ?? String(character)
        }
        let folded = translated.folding(options: [.diacriticInsensitive, .widthInsensitive],
                                        locale: Locale(identifier: "en_US_POSIX"))
        var output = ""
        for scalar in folded.unicodeScalars {
            if (0x20...0x7e).contains(scalar.value) {
                output += String(scalar)
            } else if CharacterSet.whitespacesAndNewlines.contains(scalar) {
                output += " "
            } else {
                output += "?"
            }
        }
        return output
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
let media = MediaBridge()
var capture: Capture?
var analyzer: Analyzer?
var samples = [Float](repeating: 0, count: fftSize)
var audioStart = 0.0
var silenceChecked = true
var lastMeta = 0.0
var nextFrame = 0.0
var nextProcessScan = 0.0
let frameInterval = 1.0 / frameRate
var pane = 0
var mediaReady = true
var lastMedia: (String, String, Bool)?
var pendingVideo = Data()
var mediaGeneration = -1
var videoSent = 0.0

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
            pendingVideo.removeAll()
            mediaReady = true
            lastMedia = nil
            nextFrame = nowSeconds()
            lastMeta = 0
        } else {
            usleep(500_000)
            continue
        }
    }

    if serial.fd >= 0 && capture == nil && !noAudio {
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
            continue
        }
    }

    for line in serial.readLines() {
        let message = line.trimmingCharacters(in: .whitespacesAndNewlines)
        if message.count == 2, message.first == "V",
           let requested = Int(message.dropFirst()), (0...7).contains(requested), requested != pane {
            pane = requested
            log("Pane \(requested + 1)")
            lastMedia = nil
            mediaReady = true
            pendingVideo.removeAll()
            media.update(snapshot: spotify.latestSnapshot(), pane: pane)
        } else if message == "K" {
            mediaReady = true
        } else if message == "SRC-" || message == "SRC+" {
            if !noMedia { media.switchSource(message == "SRC+" ? 1 : -1) }
        } else if message == "P" || message == "T" || message == "N" {
            if !noSpotify { spotify.request(message) }
        } else if message.hasPrefix("FPS ") || message.hasPrefix("RATE ") {
            log(message)
        }
    }

    let nowFrame = nowSeconds()
    if let activeCapture = capture, nowFrame >= nextProcessScan {
        nextProcessScan = nowFrame + 2
        if activeCapture.hasUntappedProcesses() {
            log("new audio process; restarting capture")
            activeCapture.requestRestart()
        }
    }

    if let activeCapture = capture, activeCapture.takeRestartRequest() {
        log("restarting audio capture")
        activeCapture.stop()
        capture = nil
        analyzer = nil
        silenceChecked = true
        continue
    }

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
        if !noMedia, pane != 0, pane != 7, serial.fd >= 0 {
            let snapshot = spotify.latestSnapshot()
            media.update(snapshot: snapshot, pane: pane)
            let text = media.takeText()
            if lastMedia?.0 != text.status || lastMedia?.1 != text.caption || lastMedia?.2 != text.clearVideo {
                lastMedia = (text.status, text.caption, text.clearVideo)
                var cleanStatus = text.status.split(whereSeparator: \.isWhitespace)
                    .joined(separator: " ")
                if text.clearVideo && cleanStatus.isEmpty { cleanStatus = " " }
                let cleanCaption = text.caption.split(whereSeparator: \.isWhitespace)
                    .joined(separator: " ")
                serial.write("S\(pane)\(cleanStatus)\n")
                serial.write("L\(pane)\(cleanCaption)\n")
            }
        }
    }
    let generation = media.generationID()
    if generation != mediaGeneration {
        mediaGeneration = generation
        pendingVideo.removeAll()
    }

    if !noMedia, pendingVideo.isEmpty, serial.fd >= 0,
       (mediaReady || nowFrame - videoSent > 1), let jpeg = media.takeFrame() {
        if serial.write("B\(pane)J\n") {
            mediaReady = false
            pendingVideo = jpeg
        }
    }
    // Send one chunk per loop so FFT, touch and text never queue behind a JPEG.
    if !pendingVideo.isEmpty {
        var packet = Data([0x4a])
        var count = 0
        for byte in pendingVideo {
            if count == 768 { break }
            if byte == 0x0a || byte == 0x0b {
                packet.append(0x0b)
                packet.append(byte ^ 0x20)
            } else {
                packet.append(byte)
            }
            count += 1
        }
        pendingVideo.removeFirst(count)
        packet.append(0x0a)
        if !serial.write(packet) {
            pendingVideo.removeAll()
        } else if pendingVideo.isEmpty {
            serial.write("E\(pane)\n")
            videoSent = nowSeconds()
        }
    }

    if pendingVideo.isEmpty { usleep(1_000) }
}
