import AVFoundation
import CoreMedia
import ScreenCaptureKit

struct RecordingRequest: Sendable {
    let displayID: CGDirectDisplayID
    /// Display-local points, top-left origin.
    let sourceRect: CGRect
    let pixelWidth: Int
    let pixelHeight: Int
    let fps: Int
    let systemAudio: Bool
    let microphone: Bool
    let outputURL: URL
}

/// Screen recorder: ScreenCaptureKit `SCStream` (video + system audio) and an `AVCaptureSession` microphone,
/// written by `AVAssetWriter` as MP4: H.264 at the requested frame rate, system audio and microphone as two AAC tracks.
/// Pausing cuts the paused span out of the file. Everything runs on one serial queue.
final class VideoRecorder: NSObject, SCStreamOutput, SCStreamDelegate, AVCaptureAudioDataOutputSampleBufferDelegate,
                           @unchecked Sendable {
    enum Event: Sendable {
        case started
        case finished(URL, CGSize)
        case failed(String)
    }

    private let queue = DispatchQueue(label: "io.owlshot.recorder", qos: .userInitiated)
    private var onEvent: (@MainActor (Event) -> Void)?

    // All below: only touched on `queue`.
    private var stream: SCStream?
    private var micSession: AVCaptureSession?
    private var writer: AVAssetWriter?
    private var videoInput: AVAssetWriterInput?
    private var systemInput: AVAssetWriterInput?
    private var micInput: AVAssetWriterInput?
    private var request: RecordingRequest?
    private var sessionStarted = false
    private var paused = false
    private var resumePending = false
    private var lastVideoPTS = CMTime.invalid
    private var offset = CMTime.zero
    private var frameDuration = CMTime(value: 1, timescale: 60)
    private var stopping = false

    // MARK: Control (any thread)

    func start(_ request: RecordingRequest, onEvent: @escaping @MainActor (Event) -> Void) {
        queue.async {
            self.onEvent = onEvent
            self.request = request
        }
        SCShareableContent.getExcludingDesktopWindows(false, onScreenWindowsOnly: true) { content, error in
            self.queue.async {
                self.setUp(content: content, error: error, request: request)
            }
        }
    }

    func setPaused(_ value: Bool) {
        queue.async {
            guard self.paused != value else { return }
            self.paused = value
            if !value { self.resumePending = true }
        }
    }

    /// Stops and finalizes the file; `.finished` or `.failed` follows.
    func stop() {
        queue.async { self.stopOnQueue() }
    }

    /// Stops and waits (up to `timeout`) for the file to be finalized: used when the app quits.
    func stopAndWait(timeout: TimeInterval) {
        let done = DispatchSemaphore(value: 0)
        queue.async {
            self.stopOnQueue { done.signal() }
        }
        _ = done.wait(timeout: .now() + timeout)
    }

    // MARK: Setup

    private func setUp(content: SCShareableContent?, error: Error?, request: RecordingRequest) {
        guard let content, let display = content.displays.first(where: { $0.displayID == request.displayID }) else {
            fail(error?.localizedDescription ?? "display not found")
            return
        }
        let me = content.applications.filter { $0.processID == getpid() }
        let filter = SCContentFilter(display: display, excludingApplications: me, exceptingWindows: [])
        let config = SCStreamConfiguration()
        config.sourceRect = request.sourceRect
        config.width = request.pixelWidth
        config.height = request.pixelHeight
        config.minimumFrameInterval = CMTime(value: 1, timescale: CMTimeScale(request.fps))
        config.pixelFormat = kCVPixelFormatType_32BGRA
        config.showsCursor = true
        config.queueDepth = 6
        config.capturesAudio = request.systemAudio
        config.excludesCurrentProcessAudio = true
        config.sampleRate = 48_000
        config.channelCount = 2
        frameDuration = CMTime(value: 1, timescale: CMTimeScale(request.fps))

        do {
            let writer = try AVAssetWriter(outputURL: request.outputURL, fileType: .mp4)
            let video = AVAssetWriterInput(mediaType: .video,
                                           outputSettings: VideoRecorder.videoSettings(width: request.pixelWidth, height: request.pixelHeight, fps: request.fps))
            video.expectsMediaDataInRealTime = true
            guard writer.canAdd(video) else { throw RecorderError.writer("H.264 input") }
            writer.add(video)
            if request.systemAudio {
                let audio = AVAssetWriterInput(mediaType: .audio, outputSettings: VideoRecorder.audioSettings(channels: 2))
                audio.expectsMediaDataInRealTime = true
                if writer.canAdd(audio) {
                    writer.add(audio)
                    systemInput = audio
                }
            }
            if request.microphone, let session = makeMicSession() {
                let mic = AVAssetWriterInput(mediaType: .audio, outputSettings: VideoRecorder.audioSettings(channels: 1))
                mic.expectsMediaDataInRealTime = true
                if writer.canAdd(mic) {
                    writer.add(mic)
                    micInput = mic
                    micSession = session
                }
            }
            guard writer.startWriting() else { throw RecorderError.writer(writer.error?.localizedDescription ?? "startWriting") }
            self.writer = writer
            videoInput = video

            let stream = SCStream(filter: filter, configuration: config, delegate: self)
            try stream.addStreamOutput(self, type: .screen, sampleHandlerQueue: queue)
            if request.systemAudio { try stream.addStreamOutput(self, type: .audio, sampleHandlerQueue: queue) }
            self.stream = stream
            micSession?.startRunning()
            stream.startCapture { error in
                self.queue.async {
                    if let error {
                        self.fail(error.localizedDescription)
                    } else {
                        self.emit(.started)
                    }
                }
            }
        } catch {
            fail(error.localizedDescription)
        }
    }

    private func makeMicSession() -> AVCaptureSession? {
        guard AVCaptureDevice.authorizationStatus(for: .audio) == .authorized,
              let device = AVCaptureDevice.default(for: .audio),
              let input = try? AVCaptureDeviceInput(device: device) else { return nil }
        let session = AVCaptureSession()
        let output = AVCaptureAudioDataOutput()
        guard session.canAddInput(input), session.canAddOutput(output) else { return nil }
        session.addInput(input)
        session.addOutput(output)
        output.setSampleBufferDelegate(self, queue: queue)
        return session
    }

    static func videoSettings(width: Int, height: Int, fps: Int) -> [String: Any] {
        let bitrate = max(2_000_000, min(40_000_000, width * height * fps / 8))
        return [
            AVVideoCodecKey: AVVideoCodecType.h264,
            AVVideoWidthKey: width,
            AVVideoHeightKey: height,
            AVVideoCompressionPropertiesKey: [
                AVVideoAverageBitRateKey: bitrate,
                AVVideoExpectedSourceFrameRateKey: fps,
                AVVideoMaxKeyFrameIntervalKey: fps * 2,
                AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
            ] as [String: Any],
        ]
    }

    static func audioSettings(channels: Int) -> [String: Any] {
        [
            AVFormatIDKey: kAudioFormatMPEG4AAC,
            AVSampleRateKey: 48_000,
            AVNumberOfChannelsKey: channels,
            AVEncoderBitRateKey: channels == 1 ? 96_000 : 160_000,
        ]
    }

    // MARK: Samples (queue)

    func stream(_ stream: SCStream, didOutputSampleBuffer sampleBuffer: CMSampleBuffer, of type: SCStreamOutputType) {
        guard CMSampleBufferIsValid(sampleBuffer), !stopping else { return }
        if type == .screen {
            guard VideoRecorder.isCompleteFrame(sampleBuffer) else { return }
            appendVideo(sampleBuffer)
        } else if type == .audio {
            appendAudio(sampleBuffer, to: systemInput)
        }
    }

    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer, from connection: AVCaptureConnection) {
        guard CMSampleBufferIsValid(sampleBuffer), !stopping else { return }
        appendAudio(sampleBuffer, to: micInput)
    }

    func stream(_ stream: SCStream, didStopWithError error: Error) {
        queue.async {
            if self.sessionStarted { self.stopOnQueue() } else { self.fail(error.localizedDescription) }
        }
    }

    private static func isCompleteFrame(_ sampleBuffer: CMSampleBuffer) -> Bool {
        guard let attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, createIfNecessary: false)
                as? [[SCStreamFrameInfo: Any]],
              let raw = attachments.first?[.status] as? Int,
              let status = SCFrameStatus(rawValue: raw) else { return false }
        return status == .complete
    }

    private func appendVideo(_ sampleBuffer: CMSampleBuffer) {
        guard let writer, writer.status == .writing, let input = videoInput else { return }
        let pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer)
        if !sessionStarted {
            writer.startSession(atSourceTime: pts)
            sessionStarted = true
            lastVideoPTS = pts
        }
        if paused { return }
        if resumePending {
            // Remove the paused span: the first frame after resuming follows the last one before pausing.
            let gap = CMTimeSubtract(CMTimeSubtract(pts, CMTimeAdd(lastVideoPTS, offset)), frameDuration)
            if CMTimeCompare(gap, .zero) > 0 { offset = CMTimeAdd(offset, gap) }
            resumePending = false
        }
        guard input.isReadyForMoreMediaData, let retimed = VideoRecorder.retime(sampleBuffer, by: offset) else { return }
        if input.append(retimed) { lastVideoPTS = CMTimeSubtract(pts, offset) }
    }

    private func appendAudio(_ sampleBuffer: CMSampleBuffer, to input: AVAssetWriterInput?) {
        guard let input, let writer, writer.status == .writing, sessionStarted, !paused, !resumePending,
              input.isReadyForMoreMediaData else { return }
        let pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer)
        guard CMTimeCompare(CMTimeSubtract(pts, offset), .zero) > 0,
              let retimed = VideoRecorder.retime(sampleBuffer, by: offset) else { return }
        _ = input.append(retimed)
    }

    private static func retime(_ sampleBuffer: CMSampleBuffer, by offset: CMTime) -> CMSampleBuffer? {
        if CMTimeCompare(offset, .zero) == 0 { return sampleBuffer }
        var count: CMItemCount = 0
        guard CMSampleBufferGetSampleTimingInfoArray(sampleBuffer, entryCount: 0, arrayToFill: nil,
                                                     entriesNeededOut: &count) == 0, count > 0 else { return nil }
        var timing = [CMSampleTimingInfo](repeating: CMSampleTimingInfo(), count: count)
        guard CMSampleBufferGetSampleTimingInfoArray(sampleBuffer, entryCount: count, arrayToFill: &timing,
                                                     entriesNeededOut: &count) == 0 else { return nil }
        for i in timing.indices {
            timing[i].presentationTimeStamp = CMTimeSubtract(timing[i].presentationTimeStamp, offset)
            if timing[i].decodeTimeStamp.isValid {
                timing[i].decodeTimeStamp = CMTimeSubtract(timing[i].decodeTimeStamp, offset)
            }
        }
        var out: CMSampleBuffer?
        guard CMSampleBufferCreateCopyWithNewTiming(allocator: nil, sampleBuffer: sampleBuffer, sampleTimingEntryCount: count,
                                                    sampleTimingArray: &timing, sampleBufferOut: &out) == 0 else { return nil }
        return out
    }

    // MARK: Finish (queue)

    private func stopOnQueue(_ completion: (() -> Void)? = nil) {
        guard !stopping, writer != nil || stream != nil else {
            completion?()
            return
        }
        stopping = true
        micSession?.stopRunning()
        let finishWriter = {
            self.queue.async { self.finalize(completion) }
        }
        if let stream {
            stream.stopCapture { _ in finishWriter() }
        } else {
            finishWriter()
        }
    }

    private func finalize(_ completion: (() -> Void)?) {
        guard let writer, let request else {
            reset()
            completion?()
            return
        }
        guard sessionStarted, writer.status == .writing else {
            writer.cancelWriting()
            try? FileManager.default.removeItem(at: request.outputURL)
            reset()
            fail("no frames were captured")
            completion?()
            return
        }
        videoInput?.markAsFinished()
        systemInput?.markAsFinished()
        micInput?.markAsFinished()
        writer.finishWriting {
            self.queue.async {
                let ok = writer.status == .completed
                let message = writer.error?.localizedDescription ?? "finishWriting"
                self.reset()
                if ok {
                    self.emit(.finished(request.outputURL, CGSize(width: request.pixelWidth, height: request.pixelHeight)))
                } else {
                    self.fail(message)
                }
                completion?()
            }
        }
    }

    private func reset() {
        stream = nil
        micSession = nil
        writer = nil
        videoInput = nil
        systemInput = nil
        micInput = nil
        sessionStarted = false
        paused = false
        resumePending = false
        offset = .zero
        lastVideoPTS = .invalid
        stopping = false
    }

    private func fail(_ message: String) {
        if stream != nil || writer != nil {
            micSession?.stopRunning()
            stream?.stopCapture { _ in }
            writer?.cancelWriting()
            reset()
        }
        emit(.failed(message))
    }

    private func emit(_ event: Event) {
        guard let callback = onEvent else { return }
        DispatchQueue.main.async {
            MainActor.assumeIsolated {
                callback(event)
            }
        }
    }

    private enum RecorderError: LocalizedError {
        case writer(String)
        var errorDescription: String? {
            switch self {
            case .writer(let detail): return "AVAssetWriter: \(detail)"
            }
        }
    }

    // MARK: Selftest

    /// Encodes 30 synthetic 320 × 180 frames to H.264 MP4 and checks that AAC is accepted. No capture, no permission.
    static func encoderSelfTest(to url: URL) -> (ok: Bool, detail: String) {
        try? FileManager.default.removeItem(at: url)
        guard let writer = try? AVAssetWriter(outputURL: url, fileType: .mp4) else { return (false, "AVAssetWriter") }
        let width = 320, height = 180
        let input = AVAssetWriterInput(mediaType: .video, outputSettings: videoSettings(width: width, height: height, fps: 30))
        input.expectsMediaDataInRealTime = false
        let attributes: [String: Any] = [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
            kCVPixelBufferWidthKey as String: width,
            kCVPixelBufferHeightKey as String: height,
        ]
        let adaptor = AVAssetWriterInputPixelBufferAdaptor(assetWriterInput: input, sourcePixelBufferAttributes: attributes)
        guard writer.canAdd(input) else { return (false, "H.264 input rejected") }
        writer.add(input)
        let aacStereo = writer.canApply(outputSettings: audioSettings(channels: 2), forMediaType: .audio)
        let aacMono = writer.canApply(outputSettings: audioSettings(channels: 1), forMediaType: .audio)
        guard writer.startWriting() else { return (false, writer.error?.localizedDescription ?? "startWriting") }
        writer.startSession(atSourceTime: .zero)
        for frame in 0..<30 {
            let deadline = Date().addingTimeInterval(2)
            while !input.isReadyForMoreMediaData && Date() < deadline { usleep(2_000) }
            guard let pool = adaptor.pixelBufferPool else { return (false, "no pixel buffer pool") }
            var buffer: CVPixelBuffer?
            guard CVPixelBufferPoolCreatePixelBuffer(nil, pool, &buffer) == kCVReturnSuccess, let pixels = buffer else {
                return (false, "pixel buffer")
            }
            CVPixelBufferLockBaseAddress(pixels, [])
            if let base = CVPixelBufferGetBaseAddress(pixels) {
                memset(base, Int32(frame * 8), CVPixelBufferGetBytesPerRow(pixels) * height)
            }
            CVPixelBufferUnlockBaseAddress(pixels, [])
            guard adaptor.append(pixels, withPresentationTime: CMTime(value: CMTimeValue(frame), timescale: 30)) else {
                return (false, "append frame \(frame): \(writer.error?.localizedDescription ?? "")")
            }
        }
        input.markAsFinished()
        let done = DispatchSemaphore(value: 0)
        writer.finishWriting { done.signal() }
        guard done.wait(timeout: .now() + 15) == .success else { return (false, "finishWriting timed out") }
        guard writer.status == .completed else { return (false, writer.error?.localizedDescription ?? "not completed") }
        let size = (try? FileManager.default.attributesOfItem(atPath: url.path)[.size] as? NSNumber)?.intValue ?? 0
        guard size > 0 else { return (false, "empty file") }
        guard aacStereo && aacMono else { return (false, "AAC settings rejected") }
        return (true, "H.264 30 frames, \(size) bytes, AAC stereo+mono accepted")
    }
}
