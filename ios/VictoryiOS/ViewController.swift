import UIKit
import AVFoundation
import QuartzCore
import UniformTypeIdentifiers
import Darwin
import CryptoKit

final class MetalHostView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }
    var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
}

final class PassthroughView: UIView {
    override func hitTest(_ point: CGPoint, with event: UIEvent?) -> UIView? {
        let hit = super.hitTest(point, with: event)
        return hit === self ? nil : hit
    }
}

final class ViewController: UIViewController, UIDocumentPickerDelegate {
    private let metalView = MetalHostView()
    private let splashView = UIImageView()
    private let padContainer = PassthroughView()
    private let hudContainer = UIView()
    private let label = UILabel()
    private let inspectButton = UIButton(type: .system)
    private let splashButton = UIButton(type: .system)
    private let bootButton = UIButton(type: .system)
    private let wifiSyncButton = UIButton(type: .system)
    private let pairingButton = UIButton(type: .system)
    private let toggleHudButton = UIButton(type: .system)
    private let togglePadButton = UIButton(type: .system)
    private var virtualButtons: UInt32 = 0
    private var pickingSplash = false
    private var pickingPairing = false
    private var autoBootAfterPairing = false
    private var engineRunning = false
    private var syncing = false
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

        do {
            let session = AVAudioSession.sharedInstance()
            try session.setCategory(.playback, mode: .default, options: [.mixWithOthers])
            try session.setActive(true)
        } catch {
            bootTrace("AVAudioSession setup failed: \(error.localizedDescription)")
        }

        metalView.frame = view.bounds
        metalView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        metalView.backgroundColor = .black
        metalView.metalLayer.backgroundColor = UIColor.black.cgColor
        metalView.metalLayer.contentsScale = UIScreen.main.scale
        metalView.metalLayer.contentsGravity = .resizeAspect
        view.addSubview(metalView)

        splashView.frame = view.bounds
        splashView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        splashView.contentMode = .scaleAspectFit
        splashView.backgroundColor = .clear
        view.addSubview(splashView)

        padContainer.translatesAutoresizingMaskIntoConstraints = false
        padContainer.isMultipleTouchEnabled = true
        padContainer.isHidden = true
        view.addSubview(padContainer)
        setupVirtualPad()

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
        configureButton(wifiSyncButton, title: "Wi-Fi Sync", color: .systemTeal, action: #selector(promptWifiSync))
        configureButton(pairingButton, title: "Pairing Sıfırla", color: .systemOrange, action: #selector(resetPairing))
        configureButton(toggleHudButton, title: "HUD", color: UIColor.darkGray.withAlphaComponent(0.85), action: #selector(toggleHud))
        configureButton(togglePadButton, title: "Pad", color: UIColor.darkGray.withAlphaComponent(0.85), action: #selector(togglePad))
        togglePadButton.isHidden = true
        view.addSubview(toggleHudButton)
        view.addSubview(togglePadButton)
        hudContainer.addSubview(inspectButton)
        hudContainer.addSubview(splashButton)
        hudContainer.addSubview(bootButton)
        hudContainer.addSubview(wifiSyncButton)
        hudContainer.addSubview(pairingButton)

        NSLayoutConstraint.activate([
            padContainer.leadingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.leadingAnchor),
            padContainer.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor),
            padContainer.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor),
            padContainer.bottomAnchor.constraint(equalTo: view.safeAreaLayoutGuide.bottomAnchor),

            hudContainer.leadingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.leadingAnchor),
            hudContainer.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor),
            hudContainer.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor),
            hudContainer.bottomAnchor.constraint(equalTo: view.safeAreaLayoutGuide.bottomAnchor),

            label.leadingAnchor.constraint(equalTo: hudContainer.leadingAnchor, constant: 14),
            label.trailingAnchor.constraint(equalTo: hudContainer.trailingAnchor, constant: -14),
            label.topAnchor.constraint(equalTo: hudContainer.topAnchor, constant: 14),
            label.bottomAnchor.constraint(lessThanOrEqualTo: wifiSyncButton.topAnchor, constant: -10),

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

            wifiSyncButton.leadingAnchor.constraint(equalTo: hudContainer.leadingAnchor, constant: 14),
            wifiSyncButton.trailingAnchor.constraint(equalTo: hudContainer.centerXAnchor, constant: -6),
            wifiSyncButton.bottomAnchor.constraint(equalTo: bootButton.topAnchor, constant: -10),
            wifiSyncButton.heightAnchor.constraint(equalToConstant: 42),

            pairingButton.leadingAnchor.constraint(equalTo: hudContainer.centerXAnchor, constant: 6),
            pairingButton.trailingAnchor.constraint(equalTo: hudContainer.trailingAnchor, constant: -14),
            pairingButton.bottomAnchor.constraint(equalTo: bootButton.topAnchor, constant: -10),
            pairingButton.heightAnchor.constraint(equalToConstant: 42),

            toggleHudButton.trailingAnchor.constraint(equalTo: view.safeAreaLayoutGuide.trailingAnchor, constant: -14),
            toggleHudButton.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor, constant: 14),
            toggleHudButton.widthAnchor.constraint(equalToConstant: 56),
            toggleHudButton.heightAnchor.constraint(equalToConstant: 30),

            togglePadButton.trailingAnchor.constraint(equalTo: toggleHudButton.leadingAnchor, constant: -8),
            togglePadButton.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor, constant: 14),
            togglePadButton.widthAnchor.constraint(equalToConstant: 56),
            togglePadButton.heightAnchor.constraint(equalToConstant: 30),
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

    private func makePadButton(_ title: String, bit: UInt32, tint: UIColor = UIColor(white: 0.18, alpha: 1.0),
                               round: Bool = true) -> UIButton {
        let btn = UIButton(type: .custom)
        btn.setTitle(title, for: .normal)
        btn.titleLabel?.font = UIFont.systemFont(ofSize: round ? 16 : 12, weight: .bold)
        btn.setTitleColor(.white, for: .normal)
        btn.backgroundColor = tint
        btn.alpha = 0.72
        btn.layer.cornerRadius = round ? 24 : 10
        btn.layer.borderWidth = 1.2
        btn.layer.borderColor = UIColor.white.withAlphaComponent(0.45).cgColor
        btn.translatesAutoresizingMaskIntoConstraints = false
        btn.isMultipleTouchEnabled = true
        btn.tag = Int(bit)
        btn.addTarget(self, action: #selector(padButtonDown(_:)), for: [.touchDown, .touchDragEnter])
        btn.addTarget(self, action: #selector(padButtonUp(_:)), for: [.touchUpInside, .touchUpOutside, .touchCancel, .touchDragExit])
        padContainer.addSubview(btn)
        return btn
    }

    private func setupVirtualPad() {
        // GameInput button bitmask (matches engine/shims_gdk/src/gameinput_pad.h)
        let btnUp    = makePadButton("▲", bit: 0x0040, round: false)
        let btnDown  = makePadButton("▼", bit: 0x0080, round: false)
        let btnLeft  = makePadButton("◀", bit: 0x0100, round: false)
        let btnRight = makePadButton("▶", bit: 0x0200, round: false)
        let btnLB    = makePadButton("LB", bit: 0x0400, round: false)

        let btnA     = makePadButton("A", bit: 0x0004, tint: UIColor.systemGreen.withAlphaComponent(0.85))
        let btnB     = makePadButton("B", bit: 0x0008, tint: UIColor.systemRed.withAlphaComponent(0.85))
        let btnX     = makePadButton("X", bit: 0x0010, tint: UIColor.systemBlue.withAlphaComponent(0.85))
        let btnY     = makePadButton("Y", bit: 0x0020, tint: UIColor.systemYellow.withAlphaComponent(0.85))
        let btnRB    = makePadButton("RB", bit: 0x0800, round: false)

        let btnView  = makePadButton("View", bit: 0x0002, round: false)
        let btnMenu  = makePadButton("Menu", bit: 0x0001, round: false)

        let sz: CGFloat = 48
        let gap: CGFloat = 4
        NSLayoutConstraint.activate([
            // D-Pad bottom-left
            btnLeft.leadingAnchor.constraint(equalTo: padContainer.leadingAnchor, constant: 16),
            btnLeft.bottomAnchor.constraint(equalTo: padContainer.bottomAnchor, constant: -(16 + sz + gap)),
            btnLeft.widthAnchor.constraint(equalToConstant: sz),
            btnLeft.heightAnchor.constraint(equalToConstant: sz),

            btnUp.leadingAnchor.constraint(equalTo: btnLeft.trailingAnchor, constant: gap),
            btnUp.bottomAnchor.constraint(equalTo: btnLeft.topAnchor, constant: -gap),
            btnUp.widthAnchor.constraint(equalToConstant: sz),
            btnUp.heightAnchor.constraint(equalToConstant: sz),

            btnDown.leadingAnchor.constraint(equalTo: btnUp.leadingAnchor),
            btnDown.topAnchor.constraint(equalTo: btnLeft.bottomAnchor, constant: gap),
            btnDown.widthAnchor.constraint(equalToConstant: sz),
            btnDown.heightAnchor.constraint(equalToConstant: sz),

            btnRight.leadingAnchor.constraint(equalTo: btnUp.trailingAnchor, constant: gap),
            btnRight.centerYAnchor.constraint(equalTo: btnLeft.centerYAnchor),
            btnRight.widthAnchor.constraint(equalToConstant: sz),
            btnRight.heightAnchor.constraint(equalToConstant: sz),

            btnLB.leadingAnchor.constraint(equalTo: btnLeft.leadingAnchor),
            btnLB.bottomAnchor.constraint(equalTo: btnUp.topAnchor, constant: -14),
            btnLB.widthAnchor.constraint(equalToConstant: 56),
            btnLB.heightAnchor.constraint(equalToConstant: 32),

            // Face buttons (A/B/X/Y) bottom-right
            btnB.trailingAnchor.constraint(equalTo: padContainer.trailingAnchor, constant: -16),
            btnB.bottomAnchor.constraint(equalTo: padContainer.bottomAnchor, constant: -(16 + sz + gap)),
            btnB.widthAnchor.constraint(equalToConstant: sz),
            btnB.heightAnchor.constraint(equalToConstant: sz),

            btnY.trailingAnchor.constraint(equalTo: btnB.leadingAnchor, constant: -gap),
            btnY.bottomAnchor.constraint(equalTo: btnB.topAnchor, constant: -gap),
            btnY.widthAnchor.constraint(equalToConstant: sz),
            btnY.heightAnchor.constraint(equalToConstant: sz),

            btnA.trailingAnchor.constraint(equalTo: btnY.trailingAnchor),
            btnA.topAnchor.constraint(equalTo: btnB.bottomAnchor, constant: gap),
            btnA.widthAnchor.constraint(equalToConstant: sz),
            btnA.heightAnchor.constraint(equalToConstant: sz),

            btnX.trailingAnchor.constraint(equalTo: btnY.leadingAnchor, constant: -gap),
            btnX.centerYAnchor.constraint(equalTo: btnB.centerYAnchor),
            btnX.widthAnchor.constraint(equalToConstant: sz),
            btnX.heightAnchor.constraint(equalToConstant: sz),

            btnRB.trailingAnchor.constraint(equalTo: btnB.trailingAnchor),
            btnRB.bottomAnchor.constraint(equalTo: btnY.topAnchor, constant: -14),
            btnRB.widthAnchor.constraint(equalToConstant: 56),
            btnRB.heightAnchor.constraint(equalToConstant: 32),

            // View & Menu bottom-center
            btnView.trailingAnchor.constraint(equalTo: padContainer.centerXAnchor, constant: -6),
            btnView.bottomAnchor.constraint(equalTo: padContainer.bottomAnchor, constant: -14),
            btnView.widthAnchor.constraint(equalToConstant: 58),
            btnView.heightAnchor.constraint(equalToConstant: 32),

            btnMenu.leadingAnchor.constraint(equalTo: padContainer.centerXAnchor, constant: 6),
            btnMenu.bottomAnchor.constraint(equalTo: padContainer.bottomAnchor, constant: -14),
            btnMenu.widthAnchor.constraint(equalToConstant: 58),
            btnMenu.heightAnchor.constraint(equalToConstant: 32),
        ])
    }

    @objc private func padButtonDown(_ sender: UIButton) {
        let bit = UInt32(sender.tag)
        virtualButtons |= bit
        sender.alpha = 1.0
        gta6rt_gameinput_virtual_state(virtualButtons, 0, 0, 0, 0, 0, 0)
    }

    @objc private func padButtonUp(_ sender: UIButton) {
        let bit = UInt32(sender.tag)
        virtualButtons &= ~bit
        sender.alpha = 0.72
        gta6rt_gameinput_virtual_state(virtualButtons, 0, 0, 0, 0, 0, 0)
    }

    private func clearVirtualPad() {
        if virtualButtons != 0 {
            virtualButtons = 0
            gta6rt_gameinput_virtual_state(0, 0, 0, 0, 0, 0, 0)
        }
        for sub in padContainer.subviews {
            sub.alpha = 0.72
        }
    }

    @objc private func toggleHud() {
        hudContainer.isHidden.toggle()
    }

    @objc private func togglePad() {
        padContainer.isHidden.toggle()
        if padContainer.isHidden {
            clearVirtualPad()
        }
    }

    private struct SyncManifest: Decodable {
        let version: Int
        let files: [SyncFile]
    }

    private struct SyncFile: Decodable {
        let path: String
        let size: UInt64
        let orig_size: UInt64?
        let hdr_hex: String?
        let sha256: String?
    }

    private func fileSHA256Hex(at url: URL) -> String? {
        guard let fh = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? fh.close() }
        var hasher = SHA256()
        while true {
            let chunk = (try? fh.read(upToCount: 65536)) ?? Data()
            if chunk.isEmpty { break }
            hasher.update(data: chunk)
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }

    private static let urlSegmentAllowed: CharacterSet = {
        var cs = CharacterSet.alphanumerics
        cs.insert(charactersIn: "-._~")
        return cs
    }()

    @objc private func promptWifiSync() {
        guard !engineRunning && !syncing else { return }
        let defaults = UserDefaults.standard
        let saved = defaults.string(forKey: "victory_sync_url") ?? ""
        let alert = UIAlertController(
            title: "Wi-Fi Sync",
            message: "Bilgisayarda python tools/lan_serve.py çalışıyor olmalı. Yerel URL girin:",
            preferredStyle: .alert
        )
        alert.addTextField { tf in
            tf.text = saved
            tf.placeholder = "http://<pc-ip>:8765"
            tf.keyboardType = .URL
            tf.autocorrectionType = .no
            tf.autocapitalizationType = .none
        }
        alert.addAction(UIAlertAction(title: "İptal", style: .cancel))
        alert.addAction(UIAlertAction(title: "Sync", style: .default) { [weak self, weak alert] _ in
            guard let self, let raw = alert?.textFields?.first?.text else { return }
            var trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
            while trimmed.hasSuffix("/") { trimmed.removeLast() }
            guard !trimmed.isEmpty, let baseURL = URL(string: trimmed),
                  let scheme = baseURL.scheme?.lowercased(), scheme == "http" || scheme == "https" else {
                self.peText = trimmed.isEmpty
                    ? "\n  Wi-Fi Sync adresi boş; lütfen http://<pc-ip>:8765 girin."
                    : "\n  Geçersiz URL: \(raw)"
                self.refreshLabel()
                return
            }
            defaults.set(trimmed, forKey: "victory_sync_url")
            self.startWifiSync(baseURLString: trimmed)
        })
        present(alert, animated: true)
    }

    private func buildSyncFileURL(baseURLString: String, relPath: String) -> URL? {
        let parts = relPath.split(separator: "/", omittingEmptySubsequences: false)
        var encoded: [String] = []
        encoded.reserveCapacity(parts.count)
        for seg in parts {
            let s = String(seg)
            guard !s.isEmpty, s != ".", s != "..", !s.contains("\\") else { return nil }
            guard let enc = s.addingPercentEncoding(withAllowedCharacters: Self.urlSegmentAllowed) else { return nil }
            encoded.append(enc)
        }
        return URL(string: baseURLString + "/" + encoded.joined(separator: "/"))
    }

    private func fileSize(at url: URL) -> UInt64? {
        guard let attrs = try? FileManager.default.attributesOfItem(atPath: url.path),
              let sz = attrs[.size] as? NSNumber else { return nil }
        return sz.uint64Value
    }

    private func vvfsHeaderHex(at url: URL) -> String? {
        guard let fh = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? fh.close() }
        guard let hdr = try? fh.read(upToCount: 24), hdr.count == 24 else { return nil }
        return hdr.map { String(format: "%02x", $0) }.joined()
    }

    private func startWifiSync(baseURLString: String) {
        syncing = true
        wifiSyncButton.isEnabled = false
        pairingButton.isEnabled = false
        bootButton.isEnabled = false
        UIApplication.shared.isIdleTimerDisabled = true
        peText = "\n  Wi-Fi Sync: bağlanılıyor \(baseURLString)/manifest.json ..."
        refreshLabel()
        bootTrace("wifiSync: start \(baseURLString)")

        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let self else { return }
            let cfg = URLSessionConfiguration.ephemeral
            cfg.timeoutIntervalForRequest = 20
            cfg.timeoutIntervalForResource = 3600
            cfg.waitsForConnectivity = false
            let session = URLSession(configuration: cfg)
            defer {
                session.finishTasksAndInvalidate()
                DispatchQueue.main.async {
                    self.syncing = false
                    self.wifiSyncButton.isEnabled = true
                    self.pairingButton.isEnabled = !self.engineRunning
                    self.bootButton.isEnabled = !self.engineRunning
                    UIApplication.shared.isIdleTimerDisabled = false
                    self.tryAutoLoadSplash()
                    self.refreshLabel()
                }
            }

            guard let manifestURL = URL(string: baseURLString + "/manifest.json") else {
                DispatchQueue.main.async { self.peText = "\n  Wi-Fi Sync: geçersiz manifest URL" }
                return
            }

            let manifestSem = DispatchSemaphore(value: 0)
            var manifestData: Data?
            var manifestErr: Error?
            var manifestStatus = 0
            session.dataTask(with: manifestURL) { data, resp, err in
                manifestStatus = (resp as? HTTPURLResponse)?.statusCode ?? 0
                manifestData = data
                manifestErr = err
                manifestSem.signal()
            }.resume()
            manifestSem.wait()

            if let manifestErr {
                self.bootTrace("wifiSync: manifest error \(manifestErr.localizedDescription)")
                DispatchQueue.main.async {
                    self.peText = "\n  Wi-Fi Sync hatası: \(manifestErr.localizedDescription)"
                }
                return
            }
            guard manifestStatus == 200, let manifestData,
                  let manifest = try? JSONDecoder().decode(SyncManifest.self, from: manifestData) else {
                self.bootTrace("wifiSync: bad manifest status=\(manifestStatus)")
                DispatchQueue.main.async {
                    self.peText = "\n  Wi-Fi Sync: manifest okunamadı (HTTP \(manifestStatus))"
                }
                return
            }

            let fm = FileManager.default
            guard let docs = fm.urls(for: .documentDirectory, in: .userDomainMask).first else { return }
            let gameDir = docs.appendingPathComponent("game", isDirectory: true)
            try? fm.createDirectory(at: gameDir, withIntermediateDirectories: true)

            let total = manifest.files.count
            let totalBytes = manifest.files.reduce(UInt64(0)) { $0 + $1.size }
            var doneBytes: UInt64 = 0
            var downloaded = 0
            var skipped = 0
            var failed = 0
            self.bootTrace("wifiSync: manifest files=\(total) bytes=\(totalBytes)")

            for (idx, item) in manifest.files.enumerated() {
                guard let remoteURL = self.buildSyncFileURL(baseURLString: baseURLString, relPath: item.path) else {
                    failed += 1
                    self.bootTrace("wifiSync: rejected unsafe path \(item.path)")
                    continue
                }
                let isTopVvfs = !item.path.contains("/") && item.path.lowercased().hasSuffix(".vvfs")
                let dstUrl: URL
                if isTopVvfs {
                    dstUrl = docs.appendingPathComponent(item.path)
                    let inGameVvfs = gameDir.appendingPathComponent(item.path)
                    let rawName = String(item.path.dropLast(5))
                    let inGameRaw = gameDir.appendingPathComponent(rawName)
                    let haveOrig = item.orig_size.map { $0 > 0 && self.fileSize(at: inGameRaw) == $0 } ?? false
                    let matchesVvfs: (URL) -> Bool = { url in
                        guard self.fileSize(at: url) == item.size else { return false }
                        if let wantHdr = item.hdr_hex {
                            return self.vvfsHeaderHex(at: url) == wantHdr
                        }
                        return true
                    }
                    if matchesVvfs(dstUrl) || matchesVvfs(inGameVvfs) || haveOrig {
                        skipped += 1
                        doneBytes += item.size
                        continue
                    }
                } else {
                    dstUrl = gameDir.appendingPathComponent(item.path)
                    if self.fileSize(at: dstUrl) == item.size {
                        if let wantHash = item.sha256 {
                            if self.fileSHA256Hex(at: dstUrl) == wantHash {
                                skipped += 1
                                doneBytes += item.size
                                continue
                            }
                        } else {
                            skipped += 1
                            doneBytes += item.size
                            continue
                        }
                    }
                    try? fm.createDirectory(at: dstUrl.deletingLastPathComponent(), withIntermediateDirectories: true)
                }

                if idx == 0 || idx == total - 1 || item.size >= (1 << 20) || (downloaded % 10 == 0) {
                    let mbDone = Double(doneBytes) / (1024.0 * 1024.0)
                    let mbTot = Double(totalBytes) / (1024.0 * 1024.0)
                    let msg = String(format: "\n  Sync (%d/%d) %.1f/%.1f MB\n  %@", idx + 1, total, mbDone, mbTot, item.path)
                    DispatchQueue.main.async {
                        self.peText = msg
                        self.refreshLabel()
                    }
                }

                let tmpUrl = dstUrl.appendingPathExtension("synctmp")
                try? fm.removeItem(at: tmpUrl)
                let sem = DispatchSemaphore(value: 0)
                var dlErr: Error?
                var dlStatus = 0
                var dlOK = false
                session.downloadTask(with: remoteURL) { tempLoc, resp, err in
                    defer { sem.signal() }
                    dlStatus = (resp as? HTTPURLResponse)?.statusCode ?? 0
                    if let err { dlErr = err; return }
                    guard dlStatus == 200, let tempLoc else { return }
                    do {
                        try fm.moveItem(at: tempLoc, to: tmpUrl)
                        dlOK = true
                    } catch {
                        dlErr = error
                    }
                }.resume()
                sem.wait()

                if dlOK, let gotSz = self.fileSize(at: tmpUrl), gotSz == item.size {
                    try? fm.removeItem(at: dstUrl)
                    do {
                        try fm.moveItem(at: tmpUrl, to: dstUrl)
                        downloaded += 1
                        doneBytes += item.size
                    } catch {
                        try? fm.removeItem(at: tmpUrl)
                        failed += 1
                        self.bootTrace("wifiSync: move failed \(item.path): \(error.localizedDescription)")
                    }
                } else {
                    try? fm.removeItem(at: tmpUrl)
                    failed += 1
                    let detail = dlErr?.localizedDescription ?? "HTTP \(dlStatus) size mismatch"
                    self.bootTrace("wifiSync: failed \(item.path): \(detail)")
                    if failed >= 10 {
                        self.bootTrace("wifiSync: aborting after 10 failures")
                        break
                    }
                }
            }

            let summary = "Sync bitti: \(downloaded) indi, \(skipped) atlandı, \(failed) hata (toplam \(total))"
            self.bootTrace("wifiSync: \(summary)")
            DispatchQueue.main.async {
                self.peText = "\n  \(summary)"
            }
        }
    }

    @objc private func bootGame() {
        if jit_check_debugged() {
            startEngineWithJIT()
            return
        }
        guard let pairingData = loadPairingData() else {
            pickingSplash = false
            pickingPairing = true
            autoBootAfterPairing = true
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

    private func invalidateLanCacheBitmap(rel: String, runDir: URL) {
        var h: UInt64 = 14695981039346656037
        for b in rel.utf8 {
            let low = (b >= 65 && b <= 90) ? (b + 32) : b
            h ^= UInt64(low)
            h &*= 1099511628211
        }
        let bmUrl = runDir
            .appendingPathComponent("lan_cache", isDirectory: true)
            .appendingPathComponent(String(format: "%016llx.bm", h), isDirectory: false)
        if FileManager.default.fileExists(atPath: bmUrl.path) {
            try? FileManager.default.removeItem(at: bmUrl)
            self.bootTrace("rpfstub invalidated lan_cache bitmap: \(bmUrl.lastPathComponent) for \(rel)")
        }
    }

    private func startEngineWithJIT() {
        bootTrace("startEngineWithJIT: entered")
        engineRunning = true
        splashView.isHidden = true
        bootButton.isEnabled = false
        pairingButton.isEnabled = false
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

            // Expand tiny RPF9 TOC stubs (Documents/game/rpf_stubs/<rel>.rpftoc -> Documents/game/<rel>)
            // preserving the authentic header + TOC prefix and sparsely sizing via ftruncate.
            // Resolve symlinks on both root and enumerated URLs: DocumentDirectory returns /var/...
            // while FileManager.enumerator yields /private/var/..., which breaks raw prefix matching.
            var lanStubLines: [String] = []
            let stubRoot = gameDir.appendingPathComponent("rpf_stubs", isDirectory: true).resolvingSymlinksInPath()
            if !fm.fileExists(atPath: stubRoot.path) {
                self.bootTrace("rpfstub dir missing: \(stubRoot.path)")
            } else if let enumerator = fm.enumerator(at: stubRoot, includingPropertiesForKeys: [.isRegularFileKey]) {
                var stubFiles: [URL] = []
                for case let url as URL in enumerator where url.pathExtension.lowercased() == "rpftoc" {
                    stubFiles.append(url.resolvingSymlinksInPath())
                }
                stubFiles.sort { $0.path < $1.path }
                let stubPrefix = stubRoot.path.hasSuffix("/") ? stubRoot.path : stubRoot.path + "/"
                var expanded = 0
                var skipped = 0
                var failed = 0
                for stubUrl in stubFiles {
                    let stubPath = stubUrl.path
                    guard stubPath.hasPrefix(stubPrefix) else {
                        skipped += 1
                        self.bootTrace("rpfstub skip prefix mismatch: \(stubPath) vs \(stubPrefix)")
                        continue
                    }
                    let relWithExt = String(stubPath.dropFirst(stubPrefix.count))
                    guard relWithExt.lowercased().hasSuffix(".rpftoc") else {
                        skipped += 1
                        continue
                    }
                    let rel = String(relWithExt.dropLast(7))
                    let dstUrl = gameDir.appendingPathComponent(rel, isDirectory: false)
                    guard let fh = try? FileHandle(forReadingFrom: stubUrl),
                          let hdr = try? fh.read(upToCount: 20), hdr.count == 20 else {
                        failed += 1
                        self.bootTrace("rpfstub bad header: \(rel)")
                        continue
                    }
                    let magic = String(data: hdr.subdata(in: 0..<8), encoding: .ascii) ?? ""
                    let origSize = hdr.subdata(in: 8..<16).withUnsafeBytes { $0.loadUnaligned(as: UInt64.self) }
                    let prefixLen = hdr.subdata(in: 16..<20).withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }
                    guard magic == "RPFSTUB1",
                          origSize > 0,
                          origSize <= UInt64(Int64.max),
                          UInt64(prefixLen) <= origSize,
                          Int(prefixLen) <= 16 * 1024 * 1024 else {
                        try? fh.close()
                        failed += 1
                        self.bootTrace("rpfstub invalid meta: \(rel) magic=\(magic) orig=\(origSize) pfx=\(prefixLen)")
                        continue
                    }
                    guard let prefixData = try? fh.read(upToCount: Int(prefixLen)),
                          prefixData.count == Int(prefixLen) else {
                        try? fh.close()
                        failed += 1
                        self.bootTrace("rpfstub truncated payload: \(rel)")
                        continue
                    }
                    try? fh.close()
                    let checkLen = min(prefixData.count, 4096)
                    var upToDate = false
                    if self.fileSize(at: dstUrl) == origSize,
                       let dfh = try? FileHandle(forReadingFrom: dstUrl),
                       let cur = try? dfh.read(upToCount: checkLen) {
                        try? dfh.close()
                        upToDate = (cur == prefixData.subdata(in: 0..<checkLen))
                    }
                    if upToDate {
                        skipped += 1
                        lanStubLines.append("\(rel)\t\(origSize)\t\(prefixData.count)")
                        continue
                    }
                    try? fm.createDirectory(at: dstUrl.deletingLastPathComponent(), withIntermediateDirectories: true)
                    self.invalidateLanCacheBitmap(rel: rel, runDir: runDir)
                    let fd = Darwin.open(dstUrl.path, O_RDWR | O_CREAT | O_TRUNC, 0o644)
                    guard fd >= 0 else {
                        failed += 1
                        self.bootTrace("rpfstub open failed: \(rel) errno=\(errno)")
                        continue
                    }
                    var written = 0
                    prefixData.withUnsafeBytes { raw in
                        guard let base = raw.baseAddress else { return }
                        while written < prefixData.count {
                            let n = Darwin.write(fd, base.advanced(by: written), prefixData.count - written)
                            if n <= 0 { break }
                            written += n
                        }
                    }
                    guard written == prefixData.count else {
                        let werr = errno
                        Darwin.close(fd)
                        Darwin.unlink(dstUrl.path)
                        failed += 1
                        self.bootTrace("rpfstub write failed: \(rel) wrote=\(written)/\(prefixData.count) errno=\(werr)")
                        continue
                    }
                    let trc = Darwin.ftruncate(fd, off_t(origSize))
                    let terr = errno
                    Darwin.close(fd)
                    if trc == 0 {
                        expanded += 1
                        lanStubLines.append("\(rel)\t\(origSize)\t\(prefixData.count)")
                        self.bootTrace("rpfstub ok: \(rel) prefix=\(prefixData.count) logical=\(origSize)")
                    } else {
                        Darwin.unlink(dstUrl.path)
                        failed += 1
                        self.bootTrace("rpfstub ftruncate failed: \(rel) errno=\(terr) orig=\(origSize)")
                    }
                }
                self.bootTrace("rpfstub summary: found=\(stubFiles.count) expanded=\(expanded) skipped=\(skipped) failed=\(failed)")
            } else {
                self.bootTrace("rpfstub enumerator nil: \(stubRoot.path)")
            }

            let lanStubsUrl = runDir.appendingPathComponent("lan_stubs.tsv")
            let lanStubsBody = lanStubLines.joined(separator: "\n") + (lanStubLines.isEmpty ? "" : "\n")
            try? lanStubsBody.write(to: lanStubsUrl, atomically: true, encoding: .utf8)
            if let lanUrl = UserDefaults.standard.string(forKey: "victory_sync_url")?.trimmingCharacters(in: .whitespacesAndNewlines),
               !lanUrl.isEmpty {
                setenv("GTA6RT_LAN_URL", lanUrl, 1)
                self.bootTrace("lan_range configured: stubs=\(lanStubLines.count) url=\(lanUrl)")
            } else {
                unsetenv("GTA6RT_LAN_URL")
                self.bootTrace("lan_range skipped: no victory_sync_url configured (stubs=\(lanStubLines.count))")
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
                self.hudContainer.isHidden = true
                self.togglePadButton.isHidden = false
                self.padContainer.isHidden = false
                UIApplication.shared.isIdleTimerDisabled = true
            }
            Thread.sleep(forTimeInterval: 0.1)
            self.bootTrace("startEngineWithJIT: calling gta6rt_ios_launch (4MB stack)")
            let rc = gta6rt_ios_launch(exeUrl.path, gameDir.path, runDir.path, layerPtr)
            self.bootTrace("startEngineWithJIT: gta6rt_ios_launch returned \(rc)")
            DispatchQueue.main.async {
                self.engineRunning = false
                self.peText = "\n  Engine exited with code \(rc)"
                self.bootButton.isEnabled = true
                self.pairingButton.isEnabled = true
                self.hudContainer.isHidden = false
                self.padContainer.isHidden = true
                self.togglePadButton.isHidden = true
                self.clearVirtualPad()
                UIApplication.shared.isIdleTimerDisabled = false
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

        // Skip VictoryMemoryHost startup probe: the engine does not use the extension,
        // and probing allocates 64 MB of dirty RAM permanently in the background extension.
        memHostText = "\n  MemoryHost: disabled (saves 64 MB RAM)"
        refreshLabel()
    }

    private func clearPairingFiles() -> Int {
        let fm = FileManager.default
        guard let docs = fm.urls(for: .documentDirectory, in: .userDomainMask).first else { return 0 }
        var removed = 0
        let direct = docs.appendingPathComponent("pairingFile.plist")
        if fm.fileExists(atPath: direct.path) {
            if (try? fm.removeItem(at: direct)) != nil { removed += 1 }
        }
        if let items = try? fm.contentsOfDirectory(at: docs, includingPropertiesForKeys: nil) {
            for url in items {
                let ext = url.pathExtension.lowercased()
                let name = url.lastPathComponent.lowercased()
                if ext == "mobiledevicepairing" || (ext == "plist" && name.contains("pairing")) {
                    if (try? fm.removeItem(at: url)) != nil { removed += 1 }
                }
            }
        }
        return removed
    }

    @objc private func resetPairing() {
        guard !engineRunning && !syncing else { return }
        let removed = clearPairingFiles()
        bootTrace("resetPairing: removed \(removed) file(s); opening picker")
        pickingSplash = false
        pickingPairing = true
        autoBootAfterPairing = false
        peText = "\n  Pairing sıfırlandı (\(removed) dosya silindi). Yeni .mobiledevicepairing seçin..."
        refreshLabel()
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.data, .item], asCopy: true)
        picker.delegate = self
        picker.allowsMultipleSelection = false
        present(picker, animated: true)
    }

    @objc private func pickPeFile() {
        pickingPairing = false
        autoBootAfterPairing = false
        pickingSplash = false
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.data, .item], asCopy: true)
        picker.delegate = self
        picker.allowsMultipleSelection = false
        present(picker, animated: true)
    }

    @objc private func pickSplash() {
        pickingPairing = false
        autoBootAfterPairing = false
        pickingSplash = true
        let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.image, .png], asCopy: true)
        picker.delegate = self
        picker.allowsMultipleSelection = false
        present(picker, animated: true)
    }

    func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
        pickingPairing = false
        autoBootAfterPairing = false
        pickingSplash = false
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        guard let url = urls.first else { return }
        if pickingPairing {
            let shouldBoot = autoBootAfterPairing
            pickingPairing = false
            autoBootAfterPairing = false
            let fm = FileManager.default
            let secured = url.startAccessingSecurityScopedResource()
            defer { if secured { url.stopAccessingSecurityScopedResource() } }
            if let docs = fm.urls(for: .documentDirectory, in: .userDomainMask).first,
               let data = try? Data(contentsOf: url), !data.isEmpty {
                let dst = docs.appendingPathComponent("pairingFile.plist")
                do {
                    try data.write(to: dst, options: .atomic)
                } catch {
                    peText = "\n  Pairing kaydedilemedi: \(error.localizedDescription)"
                    refreshLabel()
                    return
                }
                if shouldBoot {
                    peText = "\n  Pairing kaydedildi (\(data.count) B), JIT başlatılıyor..."
                    refreshLabel()
                    bootGame()
                } else {
                    peText = "\n  Yeni pairing kaydedildi (\(data.count) B). 'Boot GTA 6' ile başlatın."
                    bootTrace("resetPairing: saved \(url.lastPathComponent) (\(data.count) B)")
                    refreshLabel()
                }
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
