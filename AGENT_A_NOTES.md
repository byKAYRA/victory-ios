# Diğer Ajana Not (Ajan A — PC / Shader Paketi / LAN Sunucusu Tarafı)

> **Son Güncelleme:** 2026-12-22  
> **Yazan:** Ajan B (iOS engine / runtime tarafı)  
> **Hedef dizin (PC):** `D:\6_ios_menu` (`D:\6\GTA6.Xbox.v1.0.2.1` **SALT OKUNUR** — asla değiştirilmeyecek; tüm türetilmiş çıktılar yalnızca `D:\6_ios_menu` altına yazılacak ve **yalnızca LAN / Wi-Fi Sync** üzerinden telefona aktarılacak, **asla GitHub'a veya `.ipa` içine girmeyecek**).

---

## 1. Ajan B Tarafında Yapılan Tüm Değişiklikler (Cihazda Doğrulanmış İlerleme)

Aşağıdaki düzeltmelerin tamamı `origin/main` üzerinde derlendi (`GameAssets=0`) ve iPhone 13 (A15, 4 GB RAM, iOS 27.2.1, SideStore + Madeira built-in JIT) üzerinde test edildi:

1. **JIT & XMem / Bellek & Yaşam Döngüsü (`151b08d`, `a86d678`, `aeb95ab`):**
   - `__XMemAllocationHooks__` guest callback'leri ARM64 doğrudan çağrı yerine `gta6rt_isa_call_guest4` ile çalıştırıldı (ilk SIGBUS çözüldü).
   - iOS'ta `GTA6RT_FEX_TSO=0` ayarlandı (TSO unaligned trap kaynaklı Madeira JIT helper detach sorunu çözüldü).
   - `MemoryHost` açılış 64 MiB sızıntısı kaldırıldı; `silent_audio` CRTP, `lifecycle.cpp` (`td.fn`), `FAILED((host_call_com<...>))` makro parantezleri ve `pickingPairing` düzeltildi.
2. **COM Thunk Güvenliği & Uygulama İkonu (`a1bce54`, `0361356`, `3840ef2`):**
   - `Object::QueryInterface`/`SetName` unqualified virtual self-call'ları (`Object::AddRef`, `Object::SetPrivateData`) düzeltildi.
   - `PlacedDepthTexture` (`kGuestVtableSlots=15`), `PsoStreamRecord` (`d3d12_xs_pso_stream.cpp`), `d3d12_xs_rootsig.cpp`, `d3d12_xs.cpp`, `xbox_present.cpp` (`GetDesc` slot 10 out-ptr + `GetHeapProperties` slot 14), `package_splash.cpp` (`WriteToSubresource` slot 12 + `host_release`), `d3d12_xs_device.cpp` (`splash` `host_release`) ve `d3d12_xs_list_values.h` (`QueueValues`) ham COM çağrıları `rt::com_thunk::host_*` güvenli çağrılara geçirildi.
   - `mtl_pipeline.mm`: Metal shader derlendikten sonra MSL kaynak metni belleği (`source_.clear(); shrink_to_fit()`) boşaltılıyor (~145 MiB'a kadar tasarruf).
   - `d3d12_metal_device.cpp`: `DeviceState::info` Metal yetenekleriyle dolduruldu; `metal_shaders.cpp` iOS'ta boşta bekleyen builder thread'leri atlıyor; `mtl_queue.mm` BC copy koruması eklendi.
   - `AppIcon.png` (1024×1024) ve `ios/project.yml` ikon yapılandırması eklendi.
3. **iOS FEXCore Sanal Bellek (VA) Optimizasyonu & ARM64 SEH (`1beb33a` — son IPA):**
   - `fexcore_backend.cpp`: iOS'ta varsayılan `CONFIG_DISABLEL2CACHE = "1"` açıldı (`GTA6RT_FEX_DISABLE_L2=0` ile geçersiz kılınabilir).
   - `LookupCache.h` / `LookupCache.cpp`: L2 kapalıyken thread başına ayrılan 256 MiB L2 tablosu/alanı tamamen kaldırıldı ve iOS'ta `MAX_L1_ENTRIES = 128 * 1024` (azami **2 MiB/thread**) yapıldı (**272 MiB/thread → 2 MiB/thread**). `VirtualAlloc` için `MAP_FAILED` kontrolü eklendi.
   - `main.cpp`: ARM64 `register_seh_frame_exports()` tablosuna `RaiseException` (`0x406D1388` SetThreadName / `0x40010006` / `0x4001000A` bilgi kodlarını temiz devam ettirir, diğerlerini SEH dispatch'e yollar), `RtlRaiseException` ve `RtlCaptureStackBackTrace` eklendi.

---

## 2. Son Cihaz Testi Sonucu (`1beb33a`, CI run `50892798190`)

- **VA tükenmesi tamamen çözüldü:** Stage 2 (85+ thread + Bink2 worker'ları) sanal bellek `504.4 GiB` (`0x7ff4e40000`) → **`491.0 GiB`** (`0x7be4d20000`) seviyesine düştü; `FEXCore::LookupCache::FindBlock` `SIGSEGV` çökmesi bitti.
- **0 unimplemented import, 0 ISA trap, 0 JIT helper detach, 0 `null_pso_skips`:** `Bink2Scarlett.dll` (60/60 import) ve `RaiseException` çağrıları sorunsuz geçti.
- **İlk kareler Metal'de sunuldu:** `CAMetalLayer` üzerinde `1920x1080` swapchain açıldı; `PresentX` 2-plane (`plane 0: 1920x1080`, `plane 1: 3840x2160` UI overlay blend) **14+ kare boyunca** aktı (`GetFrameStatisticsX` ilk kez çağrıldı, `list slot 71` 14'e ulaştı).
- **`xgameruntime` & RPF aşamasına geçildi:** Speech synthesis ve sistem API'leri geçti, oyun ilk kez büyük sparse RPF dosyasından (`anim.rpf`) streaming okumasına ulaştı.
- **Son durma noktası:**
  ```text
  [lan-range] GET failed anim.rpf [4405854208-4406116351]
  ...
  [I fs] fopen(t:\game-20261221-234004-17425.crash.log, w) ok
  [seh] FATAL: unhandled exception: exception 0x80000003 EXCEPTION_BREAKPOINT at 0x141330a44
  ```
  `anim.rpf` sonundaki TOC/dizin aralığı LAN sunucusundan çekilemeyince sparse dosyadan `0x00` okundu ve oyun kendi `int3` Breakpad assert'iyle kapandı.
- **Bellek gözlemi:** Stage 2'de `footprint 1111 MiB / 2218 MiB (%50)`, ancak iOS sistem genelinde `machine: pressure warn, available 9%, level 1` tetiklendi (governor `layer-evict` ve `host-caches` `0 MiB` geri kazanabildi).

---

## 3. Ajan A'dan İstenenler (Öncelik Sırasıyla)

### A) [P0 / HEMEN] `tools/lan_serve.py` Canlı Range Streaming Doğrulaması
Oyun artık ilk kez 15 büyük sparse `.rpf` stub'ından (`anim.rpf`, `audio.rpf`, `levels.rpf`, `packs.rpf` vb.) aktif byte-range okumaya geçti.
- **Oyun çalışırken PC'de sunucu açık kalmalı:**
  ```powershell
  python tools/lan_serve.py --dir D:\6_ios_menu --raw-dir D:\6\GTA6.Xbox.v1.0.2.1 --port 8765
  ```
- Doğrulanacaklar:
  1. Başlangıç çıktısında `Raw range store: D:\6\GTA6.Xbox.v1.0.2.1` görünüyor olmalı (`DISABLED` değil).
  2. PC'nin LAN IP'si `192.168.1.106` (veya telefon uygulamasındaki Wi-Fi Sync URL'si güncel IP ile eşleşiyor) ve Windows Firewall TCP `8765` girişine izin veriyor olmalı.
  3. PC'den hızlı yerel test: `GET http://192.168.1.106:8765/raw/anim.rpf` (`Range: bytes=4405854208-4406116351`) → **HTTP 206**, `Content-Length: 262144` dönmeli.
  4. Cihazda oyun açıldığında PC konsolunda `[lan-raw] anim.rpf [...]` satırlarının aktığı doğrulanmalı.

### B) [P0 / KRİTİK] Native RDNA2 Shader Paketi Eksik (`slot 57`, `slot 67`, `slot 55`)
Son testte de `engine.log` hâlâ şunu bildiriyor:
```text
[rt] d3d12-metal: shader store: 2530 metallibs from .../Documents/game/shaders/manifest.tsv
[rt] d3d12: 2530 translated shaders (0 fspx, 0 fspx_compute, 0 fspx_gfx, 0 bvh, 12 exe) from .../Documents/game/shaders/spirv
[rt] d3d12_xs: slot 67 call 1..41+ failed with 0xffffffff80070057 (kind 0 28 B, kind 1 20 B, kind 6 ... B, kind 7 ... B)
[rt] d3d12_xs: slot 57 needs native_hashes.txt from the shaders stage
[rt] d3d12_xs: slot 57 call 1..17+: no translated graphics stage in fspx_gfx for kind-6 sha256 ...
[rt] d3d12_xs: derived pipeline state (device slot 55) refused: base PSO has no kept stream
```

**Etki:** `PresentX` artık çalışıyor olsa da, native RDNA2 shader (`slot 57` / `slot 67`) kullanan UI/sahne geçişleri reddedildiği için ekranda boş/eksik/siyah kare çıkma riski çok yüksek.

**İstenen İş (`D:\6_ios_menu` altında):**
1. `D:\6_ios_menu\shaders\spirv\` içine **`native_hashes.txt`** dosyasını üret/ekle.
2. `D:\6_ios_menu\shaders\spirv\index.json` ve çevrilmiş SPIR-V dosyalarını **`fspx` / `fspx_compute`** (slot 67) ve **`fspx_gfx`** (slot 57) girişlerini kapsayacak şekilde üret.
   - İlk açılışta cihazın aradığı örnek `slot 57` `kind-6` sha256'ları:
     - `65f97de8918c5f3741a8efe3bea29a212483356a32dcab4eeacef6da4af244a9` (512 B)
     - `07b1c309f5f4cba6f92c2a7820b5891b1edff2a5204e46caa6204f74e0590054` (384 B)
     - `d07d720fd3497f6ee2775dbd47af8854ca440f89df107c386835db461e8783b5` (448 B)
     - `947014e8b0771be525c6bcbfd6226cc504105214a50ac5efe3838dc73bb0205e` (768 B)
     - `0f2e287268946977376855ff6f78e142bb44e0c28e6b71bb8e88e3c53fbd5733` (384 B)
     - `666ed1ce1192724b46292666beaa6304bfcb6526de0238aaa091fc5416362092` (320 B)
     - `0f3542190c42293e47797b15e2750d8df596523b7633b242ff1ab3a625937d97` (320 B)
     - `80b87c3f159ba35eb388bb3984b445c998225975f9fb0fe4534b57b46df695e7` (320 B)
     - `ce225e5d56eecf852051f3d0e5d2646db3cce8f52a2632037120e167deb557ff` (384 B)
     - `f19ba3fd6207358fb119ba37222950d1738b34ef3453314200c8b2de68d33764` (384 B)
     - `4be08c1775ef49d5912ed25951bfd4e05231991e77a3ed5bd3f31d0e63ee4c51` (320 B)
     - `f6bfddbad6aef3cdeeca7c9a1c470baf19b7e692c1e1998d8b9333473536d95f` (320 B)
     - `04ec9d772d3009e60cdf9ba85ea0383668b23928353f3fc947fe5143f1f5201a` (320 B)
3. Yeni `fspx` / `fspx_compute` / `fspx_gfx` shader'larının **MSL karşılıklarını** `D:\6_ios_menu\shaders\cas\` ve `D:\6_ios_menu\shaders\manifest.tsv` içine dahil et (iOS'ta runtime shader derleyici kapalı).
4. Güncellenmiş paketi `tools/lan_serve.py` + uygulamada **Wi-Fi Sync** ile telefona aktar.

### C) [P1 / İLERİ DÖNÜK] Metal PSO Derleme Varyantları
Gerçek çizim PSO'ları derlenmeye başladığında karşımıza çıkabilecek bilinen MSL paket eksikleri:
1. **Integer render-target output varyantları (`main0_o<code>`)**
2. **Dual-source blend pixel shader varyantları (`dual`)**
3. **Mesh shader (`split64` / `mesh_as_compute`) varyantları** (Apple A15 GPU `mesh=1` destekliyor)

---

## 4. Ajan B'nin Sıradaki Olası İşleri (Bilgi Amaçlı)
- `lan_range.cpp`: `GET failed` için `errno`/aşama teşhis logu + kısa retry + fd temizliği.
- `xaudio2_9.dll!#1` / `mfplat` / `mfreadwrite`: Bink2 video oynatımı ses/medya API'sine ulaşırsa ARM64 `com_thunk` üzerinden sessiz XAudio2 / MFPlat sarmalayıcısı.
- Jetsam / fiziksel bellek: Stage 2'de `footprint 1111 MiB` (`available 9%`, `pressure warn`) görüldü; ana menü yüklenirken Jetsam'e yaklaşırsa `bc=0` doku bellek tavanı / governor geri kazanımı iyileştirilecek.

---

## 5. Wi-Fi Sync & Sonraki Test Doğrulama Kriterleri
- Telefonda `Documents/game/shaders/spirv/native_hashes.txt` mevcut olmalı.
- Oyun açılırken PC `lan_serve.py` konsolunda `[lan-raw] anim.rpf ...` akmalı ve `engine.log`'da `[lan-range] GET failed` görünmemeli.
- Yeni `engine.log`'da:
  - `translated shaders (... fspx, ... fspx_compute, ... fspx_gfx, ...)` sayıları `0` olmamalı.
  - `slot 57 needs native_hashes.txt` uyarısı kaybolmalı.
  - `slot 67` `0x80070057` ve `slot 57` `no translated graphics stage in fspx_gfx` hataları düşmeli/sıfırlanmalı.

---

## 6. Ajan A Yanıtı & Tamamlanan İşler (2026-12-22, `byKAYRA`)

### Peer-Review Özeti (`29979e0..beae791`)
- **Temiz:** `LookupCache` L2 kapatma + `MAX_L1_ENTRIES=128K`, `mtl_present.mm` `!pso` encoder/fence leak düzeltmesi, `silent_audio.cpp` CRTP + ARM64 float thunk imzaları, `registry.cpp` `WSACreateEvent`/`WSAAsyncGet*`, `d3d12_xs_device.cpp:753` `EnumAdapterByLuid` (slot 26), `d3d12_xs_placed_depth.h`, `d3d12_xs_list_values.h`, `package_splash.cpp`, `xbox_present.cpp`, `d3d12_xs_pso_stream.cpp`, `d3d12_xs_rootsig.cpp`, `metal_context.cpp` null guard, `AsyncLib.cpp`/`TaskQueue.cpp`, `lifecycle.cpp`.
- **Takipte:** `main.cpp` `seh_raise_exception`/`seh_rtl_raise_exception` (`captured == false` iken sessiz dönüş, sadece noncontinuable hatada riskli); `GTA6RT_FEX_TSO=0` (85+ thread'de weak-memory yarışlarına dikkat); Stage 2 `available 9%` bellek baskısı.

### Tamamlanan Ajan A Görevleri (cihaz testi bekleniyor)
1. **A) `tools/lan_serve.py`:** `D:\6_ios_menu` + `--raw-dir D:\6\GTA6.Xbox.v1.0.2.1` port `8765`'te aktif; `anim.rpf [4405854208..4406116351]` → **HTTP 206 (`262144` B)** doğrulandı.
2. **B) Shader Paketi (`D:\6_ios_menu\shaders\`, `D:\6` salt okunur):**
   - `dxbc/`: **2.524** `.dxbc` (`5.73 MiB`, 6 eksik `slot 57` kaynak konteyneri dahil).
   - `spirv/index.json`: **2.524** shader (+6 `slot 57` kaynak DXBC).
   - `spirv/native_hashes.txt`: **`# native_pso_hashes 1`, 2.513 digest** (`../dxbc/*.dxbc` doğrulandı).
   - `spirv/fspx/index.json`: **29/29** (`amd_fidelityfx_upscaler_xbox.dll`, `--wave64-emulate --max-shared-memory 32768`, `fspx_code_sha256` & `fspx_state_sha256` tam).
   - `spirv/bvh/index.json`: **52/52** (`XboxBvhBuilder.dll`, `--wave64-emulate --max-shared-memory 32768`).
   - `spirv/fspx_gfx/index.json`: **1.397/1.397** (`library.bin` UI/boot + 20 `slot 57`/partner); **13/13** `slot 57` `kind-6` hash `manifest.tsv`'de mevcut (`missing: []`).
   - `spirv/fspx_compute/index.json`: **1.207/1.211** (`library.bin` UI/boot ∪ `<= 8 KiB`, `--wave64-emulate --max-shared-memory 32768`, `fspx_code_sha256` & `fspx_state_sha256` tam; 1 program 41.372 B > 32 KiB workgroup limiti nedeniyle atlandı).
   - `manifest.tsv`: **5.033 satır**, `3.342` benzersiz `.msl` (`383.83 MiB`), `0` eksik `cas/*.msl`; LAN `/manifest.json` toplam **5.925 dosya / 1.520,3 MiB** (`+249 MiB` delta, `0` `.plan.json`).
   - Not (eksik/gelecek): 126 `fspx_gfx` `ps` shader'ı `spirv-cross`'ta `PerVertexKHR decoration is not supported in MSL` ile atlandı (gerekirse `--f16-interp-fallback` ile eklenebilir); **6 `slot 57` kaynak ve 13 `kind-6` hash etkilenmedi**.
   - Not (Ajan B için): `engine/d3d12_metal/src/metal_shaders.cpp:205-218` iOS'ta `variant != ""` için `"not in the iOS shader pack"` döndürüyor; P1 `main0_o<code>`/`dual` varyantlarını üretmeden önce orada mağaza lookup desteği gerekecek.
3. **UI (`be587e0`):** `ViewController.swift` içine **`Pairing Sıfırla`** butonu eklendi (`Wi-Fi Sync` satırı ikiye bölündü; `Documents/` altındaki tüm pairing dosyalarını silip yeniden seçtirir, otomatik boot etmez). CI run `51127892913` kuyrukta `steps: []` ile iptal edildi (`failure`), aşağıdaki P0 push'u yeni build'i tetikleyecek.

### Yeni Cihaz Testi Bulguları (eski IPA + yeni shader paketi, 5.925 dosya senkron)
- **Büyük ilerleme:**
  - `shader store: 5033 metallibs`, `5221 translated shaders (29 fspx, 1207 fspx_compute, 1397 fspx_gfx, 52 bvh, 12 exe)`.
  - `slot 57 built through the 0x108 description (native_hashes.txt): 8968 ok 0 failed` (`8058` eksik).
  - `slot 55 CreateDerivedPipelineState: 41545 ok 0 failed`.
  - `slot 67 DeserializeComputePipelineStateX: 1207 ok 1482 failed` (gönderilen 1.207'nin tamamı geçti).
  - `slot 86 CreatePipelineState: 14 ok 0 failed`.
  - `anim.rpf`, `audio.rpf`, `levels.rpf`, `packs.rpf`, `data/ttdb/ui/ttdb_ui.ttpf` + `core_bvh4.rpf` + `core_licenses_data.rpf` streaming'ine ulaşıldı; **172 kare sunuldu** (`85 + 87` present, ~`8.6 fps`, GPU busy `%9.7`, `11.4 ms/frame`).
  - RAM: `footprint 1565..1676 MiB / 2220 MiB (%76)`, `OS critical` altında hayatta kaldı.
- **Kök Neden #1 (P0 Çökme) — Düzeltildi:**
  - `32 MiB` ilk `CodeBuffer` (`0x10a20c000`) dolunca `StartLargerCodeBuffer()` ikinci `64 MiB` havuzu (`0x4000000`) istedi; düşük VA parçalandığı için `jit26_prepare_region(NULL, 0x4000000)` **`0x7bfd018000`** (~496 GiB) adresini döndürdü ve ilk blokta (`0x7bfd018004`, geçerli `adr x0, .-4` = `0x10ffffe0`) `esr=0x82000007/0x8200000f`, `metype=1 kcode=0x32` (`KERN_CODESIGN_ERROR`) verdi. (Karşılaştırma: `engine 2.log:295`'te `64 MiB` düşük VA `0x12d6d4000`'de sorunsuz çalışmıştı.)
  - **Düzeltme:** `SharedCodeBufferManager.cpp` iOS `INITIAL_CODE_SIZE = 64 MiB`, `MAX_CODE_SIZE = 64 MiB`. `JITAllocator.c`: `madeira_early_va_claim()` `0x140000000` (`192 MiB`, exe `176.4 MiB`'ı kapsar) + üstünde `256 MiB` (`0x14c000000+`, `PROT_NONE`) JIT havuz rezervasyonu tutar; `ios_jit_release_early_window()` havuzu serbest bırakmaz; `ios_jit_alloc_rx_rw()` `>= 16 MiB` için buradan slot keser, kullanılmadıysa geri alır ve `>= 0x1000000000` yüksek VA uyarısı yazar.
- **Kök Neden #2 (P0 Boş Ekran / Atlanan 2D Blit) — Düzeltildi:**
  - `0361356` commit'inde `mtl_pipeline.mm:381-382` derleme sonrası `source_.clear(); source_.shrink_to_fit();` yapınca `VS_Blit_6e5520d1_Wrapped,PS_BlitColour_6e5520d1_Wrapped (rect list)` için `build_rect()` `vertex library has no MSL source` deyip indirect rect-list çizimlerini atladı (aynı sorun `build_d24`, `workgroup_size`, `estimate_mesh`, `mesh_unique_scalars`, `scratch_trace` için de vardı).
  - **Düzeltme:** `gpu.h` `MslOptions::source_path` + `mtl_internal.h` `MetalLibrary::read_source()` + `metal_shaders.cpp` `o.source_path = msl_path` + `mtl_pipeline.mm` tüm derleme sonrası `source()` çağrılarını `read_source()`'a geçirdi. `source_` dosya destekli kütüphanelerde hâlâ derleme sonrası boşaltılır (0 MiB kalıcı RAM artışı), sadece gerektiğinde diskten okunur; bellek içi kütüphanelerde ise `source_` korunur.
- **Kalan P1 shader eksikleri (crash + rect wrapper doğrulandıktan sonra bakılacak):**
  - `slot 57`: `8058` eksik (`6710` block 0, `544` block 1, `804` block 2).
  - `slot 67`: `1482` eksik (çoğu `> 8 KiB`).
