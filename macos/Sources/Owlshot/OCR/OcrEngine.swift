import AppKit
import Vision

struct OcrOutput: Sendable {
    let text: String
    /// Recognition languages actually requested (supported subset of tr-TR, en-US).
    let languages: [String]
    let failed: Bool
}

/// Apple Vision text recognition (`VNRecognizeTextRequest`, accurate, tr-TR + en-US).
enum OcrEngine {
    static let preferredLanguages = ["tr-TR", "en-US"]

    static func supportedLanguages() -> [String] {
        (try? VNRecognizeTextRequest().supportedRecognitionLanguages()) ?? []
    }

    /// Runs off the main thread; `completion` runs on the main thread.
    static func recognize(_ image: CGImage, completion: @escaping @MainActor (OcrOutput) -> Void) {
        DispatchQueue.global(qos: .userInitiated).async {
            let output = recognizeSync(image)
            DispatchQueue.main.async {
                MainActor.assumeIsolated {
                    completion(output)
                }
            }
        }
    }

    static func recognizeSync(_ image: CGImage) -> OcrOutput {
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = .accurate
        request.usesLanguageCorrection = true
        let supported = (try? request.supportedRecognitionLanguages()) ?? []
        let languages = preferredLanguages.filter { supported.contains($0) }
        if !languages.isEmpty { request.recognitionLanguages = languages }
        let handler = VNImageRequestHandler(cgImage: image, options: [:])
        do {
            try handler.perform([request])
        } catch {
            return OcrOutput(text: "", languages: languages, failed: true)
        }
        let items: [(text: String, box: CGRect)] = (request.results ?? []).compactMap { observation in
            guard let best = observation.topCandidates(1).first else { return nil }
            let b = observation.boundingBox   // normalized, bottom-left origin
            return (best.string, CGRect(x: b.minX, y: 1 - b.maxY, width: b.width, height: b.height))
        }
        return OcrOutput(text: layout(items), languages: languages, failed: false)
    }

    /// Reading order: observations grouped into lines (vertical overlap), lines top to bottom,
    /// a blank line where the gap is larger than a line height (paragraphs).
    static func layout(_ items: [(text: String, box: CGRect)]) -> String {
        let sorted = items.sorted { $0.box.minY == $1.box.minY ? $0.box.minX < $1.box.minX : $0.box.minY < $1.box.minY }
        var lines: [[(text: String, box: CGRect)]] = []
        for item in sorted {
            if let reference = lines.last?.first {
                let overlap = min(item.box.maxY, reference.box.maxY) - max(item.box.minY, reference.box.minY)
                if overlap > 0.5 * min(item.box.height, reference.box.height) {
                    lines[lines.count - 1].append(item)
                    continue
                }
            }
            lines.append([item])
        }
        var out = ""
        var previous: CGRect?
        for line in lines {
            let ordered = line.sorted { $0.box.minX < $1.box.minX }
            let text = ordered.map { $0.text }.joined(separator: " ")
            let box = ordered.dropFirst().reduce(ordered[0].box) { $0.union($1.box) }
            if let previous {
                out += (box.minY - previous.maxY) > previous.height * 1.0 ? "\n\n" : "\n"
            }
            out += text
            previous = box
        }
        return out
    }
}

/// Editor text clean-ups (Windows OCR editor buttons).
enum OcrText {
    /// Joins the lines of each paragraph; "exam-\nple" becomes "example".
    static func joinLines(_ text: String) -> String {
        let normalized = text.replacingOccurrences(of: "\r\n", with: "\n")
        let paragraphs = normalized.components(separatedBy: "\n\n")
        return paragraphs.map { paragraph -> String in
            var result = ""
            for raw in paragraph.components(separatedBy: "\n") {
                let line = raw.trimmingCharacters(in: .whitespaces)
                guard !line.isEmpty else { continue }
                if result.isEmpty {
                    result = line
                } else if result.hasSuffix("-"), let first = line.first, first.isLowercase {
                    result.removeLast()
                    result += line
                } else {
                    result += " " + line
                }
            }
            return result
        }.joined(separator: "\n\n")
    }

    /// Collapses runs of spaces and tabs, trims every line and keeps at most one blank line.
    static func cleanSpaces(_ text: String) -> String {
        var lines: [String] = []
        for raw in text.replacingOccurrences(of: "\r\n", with: "\n").components(separatedBy: "\n") {
            let collapsed = raw.split(whereSeparator: { $0 == " " || $0 == "\t" }).joined(separator: " ")
            if collapsed.isEmpty, lines.last?.isEmpty ?? true { continue }
            lines.append(collapsed)
        }
        while lines.last?.isEmpty == true { lines.removeLast() }
        return lines.joined(separator: "\n")
    }

    static func upper(_ text: String, _ lang: Lang) -> String { text.uppercased(with: lang.locale) }
    static func lower(_ text: String, _ lang: Lang) -> String { text.lowercased(with: lang.locale) }
}
