import AppKit
import CoreLocation
import Foundation
import MapKit

// The event map bridge owns each request until its completion or cancellation.
typealias MapCallback = @convention(c) (UnsafeMutableRawPointer?, UnsafePointer<CChar>?) -> Void

private func deliverMap(_ context: UnsafeMutableRawPointer?, _ callback: MapCallback, _ body: [String: Any]) {
    guard let data = try? JSONSerialization.data(withJSONObject: body),
          let json = String(data: data, encoding: .utf8) else {
        "{\"status\":2}".withCString { callback(context, $0) }
        return
    }
    json.withCString { callback(context, $0) }
}

// One selected event owns one bounded MapKit search and snapshot request.
// The object is retained only until completion or timeout, and never requests
// the device's current location. All delegate state remains on the main queue.
private final class EventMapPreviewRequest {
    private let query: String
    private let size: CGSize
    private let context: UnsafeMutableRawPointer?
    private let callback: MapCallback
    private var retained: EventMapPreviewRequest?
    private var search: MKLocalSearch?
    private var snapshotter: MKMapSnapshotter?
    private var finished = false

    init(query: String, size: CGSize, context: UnsafeMutableRawPointer?, callback: @escaping MapCallback) {
        self.query = query; self.size = size; self.context = context; self.callback = callback
    }

    func start() {
        guard !finished else { return }
        retained = self
        DispatchQueue.main.asyncAfter(deadline: .now() + 30) { [weak self] in self?.finish(["status": 2]) }
        let request = MKLocalSearch.Request()
        request.naturalLanguageQuery = query
        let search = MKLocalSearch(request: request); self.search = search
        search.start { [weak self] response, error in
            DispatchQueue.main.async { [weak self] in
                guard let self = self, !self.finished else { return }
                guard error == nil, let response = response, let item = response.mapItems.first else {
                    self.finish(["status": 2]); return
                }
                let coordinate: CLLocationCoordinate2D
                let rawName: String
                if #available(macOS 26.0, *) {
                    coordinate = item.location.coordinate
                    rawName = item.name ?? item.addressRepresentations?.cityWithContext(.full) ?? self.query
                } else {
                    coordinate = item.placemark.coordinate
                    rawName = item.placemark.title ?? item.name ?? self.query
                }
                var region = response.boundingRegion
                guard CLLocationCoordinate2DIsValid(coordinate), region.span.latitudeDelta.isFinite,
                      region.span.longitudeDelta.isFinite, region.span.latitudeDelta > 0,
                      region.span.longitudeDelta > 0 else { self.finish(["status": 2]); return }
                // Preserve the OS-provided search extent while centering the
                // preview on the first result, whose identity is shown in UI.
                region.center = coordinate
                let options = MKMapSnapshotter.Options()
                options.region = region; options.size = self.size
                options.appearance = NSAppearance(named: .darkAqua)
                let snapshotter = MKMapSnapshotter(options: options); self.snapshotter = snapshotter
                let resolved = String(rawName.components(separatedBy: .newlines).joined(separator: ", ").prefix(256))
                snapshotter.start { [weak self] snapshot, snapshotError in
                    DispatchQueue.main.async { [weak self] in
                        guard let self = self, !self.finished else { return }
                        guard snapshotError == nil, let snapshot = snapshot, !resolved.isEmpty,
                              let tiff = snapshot.image.tiffRepresentation, let bitmap = NSBitmapImageRep(data: tiff),
                              bitmap.pixelsWide > 0, bitmap.pixelsHigh > 0, bitmap.pixelsWide <= 2048, bitmap.pixelsHigh <= 2048,
                              let png = bitmap.representation(using: .png, properties: [:]), png.count <= 1_000_000 else {
                            self.finish(["status": 2]); return
                        }
                        self.finish(["status": 0, "resolved": resolved, "image": png.base64EncodedString(),
                                     "legal": "https://www.apple.com/legal/internet-services/maps/legal-en.html"])
                    }
                }
            }
        }
    }

    private func finish(_ result: [String: Any]) {
        guard !finished else { return }
        finished = true; search?.cancel(); snapshotter?.cancel(); search = nil; snapshotter = nil
        deliverMap(context, callback, result); retained = nil
    }

    // The host may cancel on selection or preference changes. Finishing still
    // calls back once so that its explicitly owned C context can be released.
    func cancel() { finish(["status": 2]) }
}

@_cdecl("daymark_map_preview")
func daymarkMapPreview(_ raw: UnsafePointer<CChar>?, _ width: Int32, _ height: Int32,
                       _ context: UnsafeMutableRawPointer?, _ callback: @escaping MapCallback) -> UnsafeMutableRawPointer? {
    guard let raw = raw, width > 0, height > 0, width <= 2048, height <= 2048 else {
        deliverMap(context, callback, ["status": 2]); return nil
    }
    let query = String(cString: raw)
    guard !query.isEmpty, query.utf8.count <= 1024 else { deliverMap(context, callback, ["status": 2]); return nil }
    let request = EventMapPreviewRequest(query: query, size: CGSize(width: CGFloat(width), height: CGFloat(height)), context: context, callback: callback)
    let handle = Unmanaged.passRetained(request).toOpaque()
    DispatchQueue.main.async { request.start() }
    return handle
}

@_cdecl("daymark_map_cancel")
func daymarkMapCancel(_ handle: UnsafeMutableRawPointer?) {
    guard let handle = handle else { return }
    let request = Unmanaged<EventMapPreviewRequest>.fromOpaque(handle).takeRetainedValue()
    DispatchQueue.main.async { request.cancel() }
}

@_cdecl("daymark_map_release")
func daymarkMapRelease(_ handle: UnsafeMutableRawPointer?) {
    guard let handle = handle else { return }
    Unmanaged<EventMapPreviewRequest>.fromOpaque(handle).release()
}
