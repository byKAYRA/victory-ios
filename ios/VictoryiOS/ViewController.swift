import UIKit
import QuartzCore
import UniformTypeIdentifiers
import Darwin

final class MetalHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
}

final class ViewController: UIViewController, UIDocumentPickerDelegate {
    private let metalView = MetalHostView()
    private let splashView = UIImageView()
    private let hudContainer = UIView()
    private let label = UILabel()
    private let inspectButton = UIButton(type: .system)
    private let splashButton = UIButton(type: .system)
    private let bootButton = UIButton(type: .system)
    private let toggleHudButton = UIButton(type: .system)
    private var pickingSplash = false
    private var pickingPairing = false
    private var engineRunning = false
    private var baseText = ""
    private var memHostText = "\n  MemoryHost XPC: probing..."
    private var peText = "\n  PE / Splash: drop game files in Files -> VictoryiOS"
    private static let traceLock = NSLock()

    private func bootTrace(_ msg: String) {
        NSLog("[VictoryTrace] %@", msg)
        Self.traceLock.lock()
        defer { Self.traceLock.unlock() }
        guard let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first else { return }
        let logUrl = docs.appendingPathComponent("boot_trace.log")
        let line = String(format: "%.3f %@\n", Date().timeIntervalSince1970, msg)
        guard let data = line.data(using: .utf8) else { return }
        if FileManager.default.fileExists(atPath: logUrl.path) {
            if let fh = try? FileHandle(forWritingTo: logUrl) {
                _ = try? fh.seekToEnd()
                try? fh.write(contentsOf: data)
                try? fh.synchronize()
                try? fh.close()
            }
        } else {
            try? data.write(to: logUrl, options: .atomic)
        }
    }

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .black

        metalView.frame = view.bounds
        metalView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        metalView.metalLayer.contentsScale = UIScreen.main.scale
        view.addSubview(metalView)

        splashView.frame = view.bounds
        splashView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        splashView.contentMode = .scaleAspectFit
        splashView.backgroundColor = .clear
        view.addSubview(splashView)

        hudContainer.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(hudContainer)

        label.numberOfLines = 0
        label.font = UIFont.monospacedSystemFont(ofSize: 11.2, weight: .medium)
        label.textColor = .white
        label.backgroundColor = UIColor.black.withAlphaComponent(0.75)
        label.layer.cornerRadius = 12
        label.layer.masksToBounds = true
        label.translatesAutoresizingMaskIntoConstraints = false
        hudContainer.addSubview(label)

        configureButton(inspectButton, title: "Inspect PE / .vvfs", color: .systemBlue, action: #selector(pickPeFile))
        configureButton(splashButton, title: "Load Splash (xbs_splash.png)", color: .systemIndigo, action: #selector(pickSplash))
        configureButton(bootButton, title: "Boot GTA 6 (FEXCore + Metal)", color: .systemGreen, action: #selector(bootGame))
        configureButton(toggleHudButton, title: "HUD", color: UIColor.darkGray.withAlphaComponent(0.85), action: #selector(toggleHud))
        view.addSubview(toggleHudButton)
        hudContainer.addSubview(inspectButton)
        hudContainer.addSubview(splashButton)
        hudContainer.addSubview(bootButton)

        NSLayoutConstraint.activate([
            hudContainer.leadingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.leadingAnchor),
            hudContainer.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor),
            hudContainer.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor),
            hudContainer.bottomAnchor.constraint(equalTo: view.safeAreaLayoutGuide.bottomAnchor),

            label.leadingAnchor.constraint(equalTo: hudContainer.leadingAnchor, constant: 14),
            label.trailingAnchor.constraint(equalTo: hudContainer.trailingAnchor, constant: -14),
            label.topAnchor.constraint(equalTo: hudContainer.topAnchor, constant: 14),

            inspectButton.leadingAnchor.constraint(equalTo: hudContainer.leadingAnchor, constant: 14),
            inspectButton.trailingAnchor.constraint(equalTo: hudContainer.centerXAnchor, constant: -6),
            inspectButton.bottomAnchor.constraint(equalTo: hudContainer.bottomAnchor, constant: -16),
            inspectButton.heightAnchor.constraint(equalToConstant: 44),

            splashButton.leadingAnchor.constraint(equalTo: hudContainer.centerXAnchor, constant: 6),
            splashButton.trailingAnchor.constraint(equalTo: hudContainer.trailingAnchor, constant: -14),
            splashButton.bottomAnchor.constraint(equalTo: hudContainer.bottomAnchor, constant: -16),
            splashButton.heightAnchor.constraint(equalToConstant: 44),

            bootButton.leadingAnchor.constraint(equalTo: hudContainer.leadingAnchor, constant: 14),
            bootButton.trailingAnchor.constraint(equalTo: hudContainer.trailingAnchor, constant: -14),
            bootButton.bottomAnchor.constraint(equalTo: inspectButton.topAnchor, constant: -10),
            bootButton.heightAnchor.constraint(equalToConstant: 48),

            toggleHudButton.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor, constant: -14),
            toggleHudButton.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor, constant: 14),
            toggleHudButton.widthAnchor.constraint(equalToConstant: 56),
            toggleHudButton.heightAnchor.constraint(equalToConstant: 30),
        ])

        tryAutoLoadSplash()
        runDiagnostics()
    }

    private func configureButton(_ btn: UIButton, title: String, color: UIColor, action: Selector) {
        btn.setTitle(title, for: .normal)
        btn.titleLabel?.font = UIFont.systemFont(ofSize: 13, weight: .semibold)
        btn.backgroundColor = color
        btn.setTitleColor(.white, for: .normal)
        btn.layer.cornerRadius = 10
        btn.translatesAutoresizingMaskIntoConstraints = false
        btn.addTarget(self, action: action, for: .touchUpInside)
    }

    @objc private func toggleHud() {
        hudContainer.isHidden.toggle()
    }

    @objc private func bootGame() {
        if jit_check_debugged() {
            startEngineWithJIT()
            return
        }
        guard let pairingData = loadPairingData() else {
            pickingSplash = false
            pickingPairing = true
            peText = "\n  Built-in JIT için SideStore pairing dosyasını (.mobiledevicepairing) seçin..."
            refreshLabel()
            let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.data, .item], asCopy: true)
            picker.delegate = self
            picker.allowsMultipleSelection = false
            present(picker, animated: true)
            return
        }
        let scriptB64: String
        if let scriptUrl = Bundle.main.url(forResource: "madeira-jit", withExtension: "js"),
           let scriptData = try? Data(contentsOf: scriptUrl) {
            scriptB64 = scriptData.base64EncodedString()
        } else {
            scriptB64 = MadeiraJITScript.base64
        }
        bootButton.isEnabled = false
        peText = "\n  Built-in JIT (MadeiraJITHelper) başlatılıyor..."
        refreshLabel()
        startJitHelperUdpLogServer()
        bootTrace("bootGame: sending enable pid=\(getpid()) pairingBytes=\(pairingData.count) scriptB64Len=\(scriptB64.count)")
        let req = MadeiraJITRequest.enable(
            targetPID: getpid(),
            pairingData: pairingData,
            scriptBase64: scriptB64
        )
        MadeiraBuiltInJIT.send(req, started: { [weak self] in
            self?.bootTrace("MadeiraBuiltInJIT started callback")
            DispatchQueue.global(qos: .userInitiated).async {
                for i in 0..<80 {
                    if jit_check_debugged() {
                        self?.bootTrace("jit_check_debugged() == true at iter \(i)")
                        DispatchQueue.main.async { self?.startEngineWithJIT() }
                        return
                    }
                    if i == 0 || i == 20 || i == 50 {
                        self?.bootTrace("jit_check_debugged() == false at iter \(i)")
                    }
                    Thread.sleep(forTimeInterval: 0.1)
                }
                self?.bootTrace("JIT timeout after 8s")
                DispatchQueue.main.async {
                    self?.peText = "\n  JIT zaman aşımı (LocalDevVPN açık ve pairing dosyası geçerli olmalı)."
                    self?.bootButton.isEnabled = true
                    self?.refreshLabel()
                }
            }
        }, completion: { [weak self] result in
            switch result {
            case .success(let resp):
                self?.bootTrace("MadeiraBuiltInJIT completion success=\(resp.success) msg=\(resp.message)")
            case .failure(let err):
                self?.bootTrace("MadeiraBuiltInJIT completion failure=\(err.localizedDescription)")
            }
            if case .failure(let err) = result, !jit_check_debugged() {
                DispatchQueue.main.async {
                    self?.peText = "\n  Built-in JIT hatası: \(err.localizedDescription)"
                    self?.bootButton.isEnabled = true
                    self?.refreshLabel()
                }
            }
        })
    }

    private static var udpLogStarted = false

    private func startJitHelperUdpLogServer() {
        guard !Self.udpLogStarted else { return }
        Self.udpLogStarted = true
        DispatchQueue.global(qos: .utility).async {
            let s = Darwin.socket(AF_INET, SOCK_DGRAM, 0)
            guard s >= 0 else { return }
            var yes: Int32 = 1
            setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, socklen_t(MemoryLayout<Int32>.size))
            var addr = sockaddr_in()
            addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
            addr.sin_family = sa_family_t(AF_INET)
            addr.sin_port = UInt16(49152).bigEndian
            addr.sin_addr.s_addr = inet_addr("127.0.0.1")
            let bindOk = withUnsafePointer(to: &addr) {
                $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                    Darwin.bind(s, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) == 0
                }
            }
            guard bindOk else { Darwin.close(s); return }
            guard let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first else {
                Darwin.close(s); return
            }
            let logUrl = docs.appendingPathComponent("jit_helper.log")
            try? Data().write(to: logUrl, options: .atomic)
            var buf = [UInt8](repeating: 0, count: 4096)
            while true {
                let n = Darwin.recv(s, &buf, buf.count, 0)
                if n <= 0 { break }
                let chunk = Data(buf[0..<n])
                if let fh = try? FileHandle(forWritingTo: logUrl) {
                    _ = try? fh.seekToEnd()
                    try? fh.write(contentsOf: chunk)
                    try? fh.synchronize()
                    try? fh.close()
                }
            }
        }
    }

    private func loadPairingData() -> Data? {
        let fm = FileManager.default
        guard let docs = fm.urls(for: .documentDirectory, in: .userDomainMask).first else { return nil }
        let direct = docs.appendingPathComponent("pairingFile.plist")
        if let d = try? Data(contentsOf: direct), !d.isEmpty { return d }
        if let items = try? fm.contentsOfDirectory(at: docs, includingPropertiesForKeys: nil) {
            for url in items {
                let ext = url.pathExtension.lowercased()
                let name = url.lastPathComponent.lowercased()
                if ext == "mobiledevicepairing" || (ext == "plist" && name.contains("pairing")) {
                    if let d = try? Data(contentsOf: url), !d.isEmpty { return d }
                }
            }
        }
        return nil
    }

    private func startEngineWithJIT() {
        bootTrace("startEngineWithJIT: entered")
        engineRunning = true
        splashView.isHidden = true
        bootButton.isEnabled = false
        peText = "\n  JIT (CS_DEBUGGED): true\n  Preparing Documents/game..."
        refreshLabel()

        let layerPtr = Unmanaged.passUnretained(metalView.metalLayer).toOpaque()
        let thread = Thread {
            Thread.sleep(forTimeInterval: 0.15)
            self.bootTrace("startEngineWithJIT: arming trap fallback")
            jit_arm_trap_fallback()
            let fm = FileManager.default
            guard let docs = fm.urls(for: .documentDirectory, in: .userDomainMask).first else { return }
            let gameDir = docs.appendingPathComponent("game", isDirectory: true)
            let runDir = docs.appendingPathComponent("run", isDirectory: true)
            try? fm.createDirectory(at: gameDir, withIntermediateDirectories: true)
            try? fm.createDirectory(at: runDir, withIntermediateDirectories: true)

            var vvfsByName: [String: (url: URL, expected: UInt64, validHdr: Bool)] = [:]
            let scanDirs = [docs, gameDir]
            for dir in scanDirs {
                if let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil) {
                    for srcUrl in items where srcUrl.pathExtension.lowercased() == "vvfs" {
                        let rawName = srcUrl.deletingPathExtension().lastPathComponent
                        var expected: UInt64 = 0
                        var validHdr = false
                        if let fh = try? FileHandle(forReadingFrom: srcUrl) {
                            if let hdr = try? fh.read(upToCount: 32), hdr.count == 32 {
                                let magic = String(data: hdr.subdata(in: 0..<8), encoding: .ascii) ?? ""
                                let cs = hdr.subdata(in: 8..<12).withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }
                                let algo = hdr.subdata(in: 12..<16).withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }
                                expected = hdr.subdata(in: 16..<24).withUnsafeBytes { $0.loadUnaligned(as: UInt64.self) }
                                validHdr = (magic == "VVFS0001" && cs == 65536 && algo == 1)
                            }
                            try? fh.close()
                        }
                        if let existing = vvfsByName[rawName], existing.validHdr && !validHdr {
                            continue
                        }
                        vvfsByName[rawName] = (srcUrl, expected, validHdr)
                    }
                }
            }
            let vvfsEntries = vvfsByName.sorted { $0.key < $1.key }
            for (idx, entry) in vvfsEntries.enumerated() {
                let rawName = entry.key
                let srcUrl = entry.value.url
                let expected = entry.value.expected
                let dstUrl = gameDir.appendingPathComponent(rawName)
                if !entry.value.validHdr {
                    self.bootTrace("skip invalid vvfs header: \(srcUrl.lastPathComponent) expected=\(expected)")
                    continue
                }
                let have = ((try? fm.attributesOfItem(atPath: dstUrl.path)[.size]) as? NSNumber)?.uint64Value ?? 0
                if fm.fileExists(atPath: dstUrl.path) && (have != expected || (expected > 0 && have == 0)) {
                    self.bootTrace("re-unpack \(rawName): have=\(have) expected=\(expected) from=\(srcUrl.path)")
                    try? fm.removeItem(at: dstUrl)
                }
                if !fm.fileExists(atPath: dstUrl.path) {
                    DispatchQueue.main.async {
                        self.peText = "\n  Unpacking (\(idx + 1)/\(vvfsEntries.count)): \(rawName)"
                        self.refreshLabel()
                    }
                    let tmpUrl = dstUrl.appendingPathExtension("tmp")
                    try? fm.removeItem(at: tmpUrl)
                    let ok = victory_ios_unpack_vvfs(srcUrl.path, tmpUrl.path)
                    if ok {
                        try? fm.moveItem(at: tmpUrl, to: dstUrl)
                        let sz = ((try? fm.attributesOfItem(atPath: dstUrl.path)[.size]) as? NSNumber)?.uint64Value ?? 0
                        self.bootTrace("unpack ok: \(rawName) bytes=\(sz)")
                    } else {
                        try? fm.removeItem(at: tmpUrl)
                        self.bootTrace("unpack FAILED: \(rawName)")
                    }
                }
            }

            let exeUrl = gameDir.appendingPathComponent("game_scarlett_master.exe")
            let exeExists = fm.fileExists(atPath: exeUrl.path)
            self.bootTrace("startEngineWithJIT: exeExists=\(exeExists) path=\(exeUrl.path)")
            guard exeExists else {
                DispatchQueue.main.async {
                    self.engineRunning = false
                    self.peText = "\n  Missing game_scarlett_master.exe(.vvfs) in Files -> VictoryiOS"
                    self.bootButton.isEnabled = true
                    self.refreshLabel()
                }
                return
            }

            DispatchQueue.main.async {
                self.peText = "\n  Booting game_scarlett_master.exe (JIT=true)..."
                self.refreshLabel()
            }
            Thread.sleep(forTimeInterval: 0.1)
            self.bootTrace("startEngineWithJIT: calling gta6rt_ios_launch (4MB stack)")
            let rc = gta6rt_ios_launch(exeUrl.path, gameDir.path, runDir.path, layerPtr)
            self.bootTrace("startEngineWithJIT: gta6rt_ios_launch returned \(rc)")
            DispatchQueue.main.async {
                self.engineRunning = false
                self.peText = "\n  Engine exited with code \(rc)"
                self.bootButton.isEnabled = true
                self.refreshLabel()
            }
        }
        thread.stackSize = 4 * 1024 * 1024
        thread.qualityOfService = .userInteractive
        thread.start()
    }

    private func tryAutoLoadSplash() {
        let fm = FileManager.default
        guard let docs = fm.urls(for: .documentDirectory, in: .userDomainMask).first else { return }
        let candidates = [
            docs.appendingPathComponent("xbs_splash.png"),
            docs.appendingPathComponent("game/xbs_splash.png"),
            docs.appendingPathComponent("Game/xbs_splash.png"),
            docs.appendingPathComponent("GTA6.Xbox.v1.0.2.1/xbs_splash.png"),
        ]
        for url in candidates where fm.fileExists(atPath: url.path) {
            if let img = UIImage(contentsOfFile: url.path) {
                splashView.image = img
                peText = "\n  Splash loaded: \(url.lastPathComponent)"
                break
            }
        }
    }

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        guard !engineRunning else { return }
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
          Victory-iOS (Phase 3/4 Bring-Up)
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
        pickingSplash = false
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.data, .item], asCopy: true)
        picker.delegate = self
        picker.allowsMultipleSelection = false
        present(picker, animated: true)
    }

    @objc private func pickSplash() {
        pickingSplash = true
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.image, .png], asCopy: true)
        picker.delegate = self
        picker.allowsMultipleSelection = false
        present(picker, animated: true)
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        guard let url = urls.first else { return }
        if pickingPairing {
            pickingPairing = false
            let fm = FileManager.default
            if let docs = fm.urls(for: .documentDirectory, in: .userDomainMask).first,
               let data = try? Data(contentsOf: url), !data.isEmpty {
                let dst = docs.appendingPathComponent("pairingFile.plist")
                try? data.write(to: dst, options: .atomic)
                peText = "\n  Pairing kaydedildi, JIT başlatılıyor..."
                refreshLabel()
                bootGame()
                return
            }
            peText = "\n  Pairing dosyası okunamadı."
            refreshLabel()
            return
        }
        if pickingSplash {
            if let img = UIImage(contentsOfFile: url.path) {
                splashView.image = img
                peText = "\n  Splash loaded: \(url.lastPathComponent)"
                hudContainer.isHidden = true
            }
            refreshLabel()
            return
        }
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
