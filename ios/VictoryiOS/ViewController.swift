import UIKit
import QuartzCore
import UniformTypeIdentifiers

final class MetalHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
}

final class ViewController: UIViewController, UIDocumentPickerDelegate {
    private let metalView = MetalHostView()
    private let label = UILabel()
    private let inspectButton = UIButton(type: .system)
    private var baseText = ""
    private var memHostText = "\n  MemoryHost XPC: probing..."
    private var peText = "\n  PE Inspector: Tap button to pick .exe/.dll"

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black

        metalView.frame = view.bounds
        metalView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        metalView.metalLayer.contentsScale = UIScreen.main.scale
        view.addSubview(metalView)

        label.numberOfLines = 0
        label.font = UIFont.monospacedSystemFont(ofSize: 11.5, weight: .medium)
        label.textColor = .white
        label.backgroundColor = UIColor.black.withAlphaComponent(0.75)
        label.layer.cornerRadius = 12
        label.layer.masksToBounds = true
        label.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(label)

        inspectButton.setTitle("Inspect PE (.exe / .dll) from Files", for: .normal)
        inspectButton.titleLabel?.font = UIFont.systemFont(ofSize: 14, weight: .semibold)
        inspectButton.backgroundColor = UIColor.systemBlue
        inspectButton.setTitleColor(.white, for: .normal)
        inspectButton.layer.cornerRadius = 10
        inspectButton.translatesAutoresizingMaskIntoConstraints = false
        inspectButton.addTarget(self, action: #selector(pickPeFile), for: .touchUpInside)
        view.addSubview(inspectButton)

        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.leadingAnchor, constant: 14),
            label.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor, constant: -14),
            label.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor, constant: 14),

            inspectButton.leadingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.leadingAnchor, constant: 14),
            inspectButton.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor, constant: -14),
            inspectButton.bottomAnchor.constraint(equalTo: view.safeAreaLayoutGuide.bottomAnchor, constant: -16),
            inspectButton.heightAnchor.constraint(equalToConstant: 46),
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

    private func refreshLabel() {
        label.text = baseText + memHostText + peText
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
          Victory-iOS (Phase 3 Foundation)
          -----------------------------------
          GPU: \(devName)
          Metal / Mesh Shaders: \(probe.metal_ok) / \(probe.supports_mesh_shaders)
          Zero-Copy / vm_remap: \(probe.zero_copy_ok) / \(probe.vm_remap_ok)
          Platform / VFS+LZFSE: \(probe.platform_tests_passed)/\(probe.platform_tests_total) | \(probe.vfs_tests_passed)/\(probe.vfs_tests_total)
          Increased-Mem Entitl.: \(probe.increased_memory_entitlement)
          Jetsam Footprint/Avail: \(probe.phys_footprint_mb) / \(probe.available_memory_mb) MB
          Working Set / MaxBuf: \(probe.recommended_working_set_mb) / \(probe.max_buffer_length_mb) MB
          Status: \(status)
        """
        refreshLabel()

        victory_memhost_probe { [weak self] mh in
            guard let self else { return }
            let err = withUnsafePointer(to: mh.error_msg) {
                $0.withMemoryRebound(to: CChar.self, capacity: 128) { String(cString: $0) }
            }
            self.memHostText = """

              MemoryHost (com.apple.ar.viewer):
                Connected: \(mh.connected) (PID \(mh.ext_pid)) | 64MB: \(mh.mapped_64mb_ok)
                Ext: \(mh.ext_footprint_mb)/\(mh.ext_available_mb) MB | Main: \(mh.main_footprint_after_mb)/\(mh.main_available_after_mb) MB
                Note: \(err.isEmpty ? "OK" : err)
            """
            self.refreshLabel()
        }
    }

    @objc private func pickPeFile() {
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.data, .item], asCopy: true)
        picker.delegate = self
        picker.allowsMultipleSelection = false
        present(picker, animated: true)
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        guard let url = urls.first else { return }
        let res = url.path.withCString { victory_ios_inspect_pe($0) }
        let summary = withUnsafePointer(to: res.summary) {
            $0.withMemoryRebound(to: CChar.self, capacity: 256) { String(cString: $0) }
        }
        peText = """

          PE Inspector (\(url.lastPathComponent)):
            OK: \(res.ok) | TLS: \(res.has_tls) | .pdata: \(res.has_pdata)
            Entry RVA: 0x\(String(res.entry_rva, radix: 16))
            \(summary)
        """
        refreshLabel()
    }
}
