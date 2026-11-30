import AppKit

// Render Finder-ready representations while retaining the unmodified source art.
// The transparent canvas and mask are generated at every resolution so Finder
// does not depend on the asset-catalog masking used by other icon pipelines.
@main struct GenerateIcon {
    @MainActor static func main() throws {
        guard CommandLine.arguments.count == 3 else {
            throw NSError(domain: "Daymark.Icon", code: 1, userInfo: [NSLocalizedDescriptionKey: "Usage: DaymarkIconGenerator <square master.png> <output.iconset>"])
        }
        let source = URL(fileURLWithPath: CommandLine.arguments[1])
        let directory = URL(fileURLWithPath: CommandLine.arguments[2])
        let masterData = try Data(contentsOf: source)
        guard let master = NSBitmapImageRep(data: masterData),
              master.pixelsWide == master.pixelsHigh, master.pixelsWide >= 512,
              let image = master.cgImage else {
            throw NSError(domain: "Daymark.Icon", code: 2, userInfo: [NSLocalizedDescriptionKey: "The app icon master must be a square PNG of at least 512 pixels"])
        }
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        for size in [16, 32, 128, 256, 512] {
            for scale in [1, 2] {
                let pixels = size * scale
                let suffix = scale == 2 ? "@2x" : ""
                let output = directory.appendingPathComponent("icon_\(size)x\(size)\(suffix).png")
                guard let context = CGContext(data: nil, width: pixels, height: pixels,
                                              bitsPerComponent: 8, bytesPerRow: pixels * 4,
                                              space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                              bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else {
                    throw NSError(domain: "Daymark.Icon", code: 4, userInfo: [NSLocalizedDescriptionKey: "Unable to create the app icon bitmap"])
                }
                // Own the canvas in this invocation; no process-wide image or
                // filesystem state is required beyond the explicit input/output.
                let side = CGFloat(pixels)
                let iconRect = CGRect(x: side * 0.1, y: side * 0.1,
                                      width: side * 0.8, height: side * 0.8)
                let radius = iconRect.width * 0.225
                context.clear(CGRect(x: 0, y: 0, width: side, height: side))
                context.setAllowsAntialiasing(true)
                context.addPath(CGPath(roundedRect: iconRect, cornerWidth: radius,
                                       cornerHeight: radius, transform: nil))
                context.clip()
                context.interpolationQuality = .high
                context.draw(image, in: iconRect)
                guard let resized = context.makeImage(),
                      let png = NSBitmapImageRep(cgImage: resized).representation(using: .png, properties: [:]) else {
                    throw NSError(domain: "Daymark.Icon", code: 5, userInfo: [NSLocalizedDescriptionKey: "Unable to encode the app icon PNG"])
                }
                try png.write(to: output)
            }
        }
    }
}
