import UIKit
import QuartzCore

final class MetalHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
}

final class ViewController: UIViewController {
    private let metalView = MetalHostView()
    private let label = UILabel()

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black

        metalView.frame = view.bounds
        metalView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        metalView.metalLayer.contentsScale = UIScreen.main.scale
        view.addSubview(metalView)

        label.numberOfLines = 0
        label.font = UIFont.monospacedSystemFont(ofSize: 13, weight: .medium)
        label.textColor = .white
        label.backgroundColor = UIColor.black.withAlphaComponent(0.65)
        label.layer.cornerRadius = 12
        label.layer.masksToBounds = true
        label.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(label)

        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.leadingAnchor, constant: 16),
            label.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor, constant: -16),
            label.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor, constant: 16),
        ])

        runDiagnostics()
    }

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        let scale = UIScreen.main.scale
        metalView.metalLayer.drawableSize = CGSize(
            width: metalView.bounds.width * scale,
            height: metalView.bounds.height * scale
        )
        let layerPtr = Unmanaged.passUnretained(metalView.metalLayer).toOpaque()
        _ = victory_ios_render_layer(layerPtr)
    }

    private func runDiagnostics() {
        let probe = victory_ios_run_probe()
        let devName = withUnsafePointer(to: probe.device_name) {
            $0.withMemoryRebound(to: CChar.self, capacity: 128) { String(cString: $0) }
        }
        let status = withUnsafePointer(to: probe.status_msg) {
            $0.withMemoryRebound(to: CChar.self, capacity: 256) { String(cString: $0) }
        }

        label.text = """
          Victory-iOS (Milestone 1 Probe)
          -------------------------------
          GPU: \(devName)
          Metal OK: \(probe.metal_ok)
          Apple7 / Apple8 (A15): \(probe.supports_apple7) / \(probe.supports_apple8)
          Mesh Shaders: \(probe.supports_mesh_shaders)
          Zero-Copy MTLBuffer: \(probe.zero_copy_ok)
          mach_vm_remap Alias: \(probe.vm_remap_ok)
          Working Set Rec: \(probe.recommended_working_set_mb) MB
          Max Buffer Len: \(probe.max_buffer_length_mb) MB
          Jetsam Footprint: \(probe.phys_footprint_mb) MB
          Jetsam Available: \(probe.available_memory_mb) MB
          Status: \(status)
        """
    }
}
