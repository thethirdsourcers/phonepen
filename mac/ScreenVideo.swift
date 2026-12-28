import ScreenCaptureKit
import VideoToolbox

/// What the phone shows under its ink, and how large.
struct ScreenSource: Equatable {
    enum What: Equatable { case display(CGDirectDisplayID), window(CGWindowID) }
    var what: What
    var width, height: Int
}

/// Films a display or a window for the phone, without PhonePen's own ink: the phone draws that itself.
/// A picture is only compressed when there is room for it on the way, so a slow network means fewer pictures and never late ones.
final class ScreenVideo: NSObject, SCStreamOutput, SCStreamDelegate {
    let source: ScreenSource
    private let send: @MainActor (ScreenVideo, Data) -> Void
    private let ended: @MainActor (ScreenVideo, Error) -> Void
    private let queue = DispatchQueue(label: "phonepen.screen", qos: .userInteractive) // everything below is only used on it
    private var stream: SCStream?
    private var encoder: VTCompressionSession?
    private var newest: CVPixelBuffer? // not sent yet
    private var made = 0, arrived = 0
    private var stopped = false

    init(_ source: ScreenSource, send: @escaping @MainActor (ScreenVideo, Data) -> Void, ended: @escaping @MainActor (ScreenVideo, Error) -> Void) {
        self.source = source
        self.send = send
        self.ended = ended
    }

    func start() {
        Task {
            do {
                let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: true)
                let filter: SCContentFilter
                switch source.what {
                case .display(let id):
                    guard let d = content.displays.first(where: { $0.displayID == id }) else { throw CocoaError(.fileNoSuchFile) }
                    filter = SCContentFilter(display: d, excludingApplications: content.applications.filter { $0.processID == getpid() }, exceptingWindows: [])
                case .window(let id):
                    guard let w = content.windows.first(where: { $0.windowID == id }) else { throw CocoaError(.fileNoSuchFile) }
                    filter = SCContentFilter(desktopIndependentWindow: w)
                }
                let c = SCStreamConfiguration()
                c.width = source.width
                c.height = source.height
                c.preservesAspectRatio = false // it is right already, but for the rounding
                c.ignoreShadowsSingleWindow = true
                c.minimumFrameInterval = CMTime(value: 1, timescale: 60)
                c.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
                c.colorMatrix = CGDisplayStream.yCbCrMatrix_ITU_R_709_2
                c.colorSpaceName = CGColorSpace.sRGB
                let s = SCStream(filter: filter, configuration: c, delegate: self)
                try s.addStreamOutput(self, type: .screen, sampleHandlerQueue: queue)
                try await s.startCapture()
                queue.async { if self.stopped { s.stopCapture { _ in } } else { self.stream = s } }
            } catch { fail(error) }
        }
    }

    func stop() {
        queue.async {
            self.stopped = true
            self.newest = nil
            self.stream?.stopCapture { _ in }
            self.stream = nil
            self.encoder.map(VTCompressionSessionInvalidate)
            self.encoder = nil
        }
    }

    /// The phone has this many of our pictures.
    func arrived(_ n: Int) { queue.async { self.arrived = n; self.next() } }

    func stream(_ stream: SCStream, didStopWithError error: Error) { fail(error) }

    func stream(_ stream: SCStream, didOutputSampleBuffer b: CMSampleBuffer, of type: SCStreamOutputType) {
        guard let info = (CMSampleBufferGetSampleAttachmentsArray(b, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]])?.first,
              info[.status] as? Int == SCFrameStatus.complete.rawValue, let picture = b.imageBuffer else { return } // nothing changed
        show(picture)
    }

    func show(_ picture: CVPixelBuffer) {
        dispatchPrecondition(condition: .onQueue(queue))
        newest = picture
        next()
    }

    private func next() {
        guard !stopped, made - arrived < 2, let picture = newest else { return }
        do {
            let e = try encoder ?? Self.encoder(source.width, source.height)
            encoder = e
            newest = nil
            made += 1
            let status = VTCompressionSessionEncodeFrame(e, imageBuffer: picture, presentationTimeStamp: CMClockGetTime(CMClockGetHostTimeClock()),
                                                         duration: .invalid, frameProperties: nil, infoFlagsOut: nil) { [weak self] status, _, sample in
                guard let self else { return }
                guard status == noErr, let sample, let data = self.pack(sample) else {
                    return self.fail(NSError(domain: NSOSStatusErrorDomain, code: Int(status)))
                }
                DispatchQueue.main.async { MainActor.assumeIsolated { self.send(self, data) } }
            }
            guard status == noErr else { throw NSError(domain: NSOSStatusErrorDomain, code: Int(status)) }
        } catch { fail(error) }
    }

    private func fail(_ error: Error) {
        queue.async {
            guard !self.stopped else { return }
            self.stop()
            DispatchQueue.main.async { MainActor.assumeIsolated { self.ended(self, error) } }
        }
    }

    private static func encoder(_ width: Int, _ height: Int) throws -> VTCompressionSession {
        var made: VTCompressionSession?
        let status = VTCompressionSessionCreate(allocator: nil, width: Int32(width), height: Int32(height), codecType: kCMVideoCodecType_H264,
                                                encoderSpecification: nil, imageBufferAttributes: nil, compressedDataAllocator: nil,
                                                outputCallback: nil, refcon: nil, compressionSessionOut: &made)
        guard status == noErr, let made else { throw NSError(domain: NSOSStatusErrorDomain, code: Int(status)) }
        for (key, value) in [
            (kVTCompressionPropertyKey_RealTime, true),
            (kVTCompressionPropertyKey_AllowFrameReordering, false),
            (kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_High_AutoLevel),
            (kVTCompressionPropertyKey_ExpectedFrameRate, 60),
            (kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, true),
            (kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_709_2),
            (kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_ITU_R_709_2),
            (kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2),
            // Every picture is as sharp as the last: with a bit rate instead, a page that stands still would stay as blurry as its first picture.
            (kVTCompressionPropertyKey_Quality, 0.6),
            // Nothing gets lost on the way, so only the first picture has to stand on its own.
            (kVTCompressionPropertyKey_MaxKeyFrameInterval, 1_000_000),
            (kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, 1_000_000),
        ] as [(CFString, Any)] { VTSessionSetProperty(made, key: key, value: value as CFTypeRef) }
        return made
    }

    // MARK: Format, see README.md

    /// 0 and the picture, or for one that stands on its own: 1, width, height, length of the decoder's settings, these, the picture.
    private func pack(_ sample: CMSampleBuffer) -> Data? {
        guard let block = sample.dataBuffer, var picture = try? block.dataBytes(), Self.startCodes(&picture) else { return nil }
        let info = (CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: false) as? [[CFString: Any]])?.first
        if info?[kCMSampleAttachmentKey_NotSync] as? Bool == true { return Data([0]) + picture }
        guard let format = sample.formatDescription else { return nil }
        var settings = Data()
        for i in 0..<2 { // the sequence's, then the picture's
            var p: UnsafePointer<UInt8>?, n = 0
            guard CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, parameterSetIndex: i, parameterSetPointerOut: &p, parameterSetSizeOut: &n,
                                                                     parameterSetCountOut: nil, nalUnitHeaderLengthOut: nil) == noErr, let p else { return nil }
            settings += [0, 0, 0, 1] + Data(bytes: p, count: n)
        }
        return [source.width, source.height, settings.count].reduce(into: Data([1])) { $0 += [UInt8($1 >> 8), UInt8($1 & 255)] } + settings + picture
    }

    /// Apple writes each part's length in front of it, Android wants 0 0 0 1 there. Both take 4 bytes.
    static func startCodes(_ d: inout Data) -> Bool {
        var i = 0
        while i + 4 <= d.count {
            let n = d[i..<(i + 4)].reduce(0) { $0 << 8 | Int($1) }
            d.replaceSubrange(i..<(i + 4), with: [0, 0, 0, 1])
            i += 4 + n
        }
        return i == d.count
    }

    /// Cuts a picture into messages: 1 (no JSON starts with it), 1 if it's the last piece, the piece.
    static func pieces(_ picture: Data) -> [Data] {
        let most = 65535 - 16 - 2
        return stride(from: 0, to: picture.count, by: most).map { Data([1, $0 + most >= picture.count ? 1 : 0]) + picture[$0..<min($0 + most, picture.count)] }
    }
}
