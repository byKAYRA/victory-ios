import UIKit
import QuartzCore

final class MetalHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
}

final class ViewController: UIViewController {
    private let metalView = MetalHostView()
    private let label = UILabel()
    private var baseText = ""

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black

        metalView.frame = view.bounds
        metalView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        metalView.metalLayer.contentsScale = UIScreen.main.scale
        view.addSubview(metalView)

        label.numberOfLines = 0
        label.font = UIFont.monospacedSystemFont(ofSize: 12, weight: .medium)
        label.textColor = .white
        label.backgroundColor = UIColor.black.withAlphaComponent(0.72)
        label.layer.cornerRadius = 12
        label.layer.masksToBounds = true
        label.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(label)

        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.leadingAnchor, constant: 14),
            label.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor, constant: -14),
            label.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor, constant: 14),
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

        baseText = """
          Victory-iOS (Phase 2 Probe)
          --------------------------------
          GPU: \(devName)
          Metal / Mesh Shaders: \(probe.metal_ok) / \(probe.supports_mesh_shaders)
          Zero-Copy / vm_remap: \(probe.zero_copy_ok) / \(probe.vm_remap_ok)
          Platform Tests: \(probe.platform_tests_passed)/\(probe.platform_tests_total)
          Increased-Mem Entitl.: \(probe.increased_memory_entitlement)
          Jetsam Footprint: \(probe.phys_footprint_mb) MB
          Jetsam Available: \(probe.available_memory_mb) MB
          Working Set / MaxBuf: \(probe.recommended_working_set_mb) / \(probe.max_buffer_length_mb) MB
          Status: \(status)
        """
        label.text = baseText + "\n  MemoryHost XPC: probing..."

        victory_memhost_probe { [weak self] mh in
            guard let self else { return }
            let err = withUnsafePointer(to: mh.error_msg) {
                $0.withMemoryRebound(to: CChar.self, capacity: 128) { String(cString: $0) }
            }
            let mhText = """
              MemoryHost (com.apple.ar.viewer):
                Connected: \(mh.connected) (PID \(mh.ext_pid))
                64MB Map OK: \(mh.mapped_64mb_ok)
                Ext Footprint/Avail: \(mh.ext_footprint_mb) / \(mh.ext_available_mb) MB
                Main After: \(mh.main_footprint_after_mb) / \(mh.main_available_after_mb) MB
                Note: \(err.isEmpty ? "OK" : err)
            """
            self.label.text = self.baseText + "\n" + mhText
        }
    }
}
