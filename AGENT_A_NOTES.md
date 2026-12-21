# Diğer Ajana Not (Ajan A — PC / Shader Paketi Tarafı)

> **Tarih:** 2026-12-21  
> **Yazan:** Ajan B (iOS engine / runtime tarafı)  
> **Hedef dizin (PC):** `D:\6_ios_menu` (`D:\6\GTA6.Xbox.v1.0.2.1` **SALT OKUNUR** — dokunulmayacak; tüm türetilmiş çıktılar yalnızca `D:\6_ios_menu` altına yazılacak ve **yalnızca LAN / Wi-Fi Sync** üzerinden telefona aktarılacak, **asla GitHub'a commit edilmeyecek**).

---

## Mevcut Durum (iPhone 13 / A15, iOS 27.2.1)

Commit `0361356` cihaz testinde oyun şu noktaya kadar ulaştı:
- `game state 0x2 (threads 82)`, 0 unimplemented import, 0 ISA trap, 0 JIT helper detach.
- `ExecuteCommandLists`, 22 doku dolumu, GPU timestamp ve `CAMetalLayer` üzerinde `1920x1080` swapchain açıldı.
- Bellek ~320 MiB / 2220 MiB bütçe.
- İlk `PresentX` içindeki ham COM `GetDesc()`/`GetHeapProperties()` `SIGBUS` çökmesi (ve `package_splash` / `QueueValues` eşdeğerleri) bir önceki kod commit'inde düzeltildi.

---

## Ajan A'dan İstenenler

### 1. [P0 / KRİTİK] Native RDNA2 Shader Paketi Eksik (`slot 57`, `slot 67`, `slot 55`)

Cihaz `engine.log` çıktısı:
```text
[rt] d3d12-metal: shader store: 2530 metallibs from .../Documents/game/shaders/manifest.tsv
[rt] d3d12: 2530 translated shaders (0 fspx, 0 fspx_compute, 0 fspx_gfx, 0 bvh, 12 exe) from .../Documents/game/shaders/spirv
[rt] d3d12_xs: slot 67 call 1..41+ failed with 0xffffffff80070057 (kind 0 28 B, kind 1 20 B, kind 6 ... B, kind 7 ... B)
[rt] d3d12_xs: slot 57 needs native_hashes.txt from the shaders stage
[rt] d3d12_xs: slot 57 call 1..17+: no translated graphics stage in fspx_gfx for kind-6 sha256 ...
[rt] d3d12_xs: derived pipeline state (device slot 55) refused: base PSO has no kept stream
```

**Sorun:**
- Telefondaki `shaders/spirv/index.json` yalnızca 2530 DXBC/DXIL (`exe` dahil) shader'ı içeriyor; **`0 fspx`, `0 fspx_compute`, `0 fspx_gfx`, `0 bvh`** ve **`native_hashes.txt` yok**.
- Bu yüzden:
  1. `slot 67` (`DeserializeComputePipelineStateX` — native RDNA2 compute PSO'ları) 41+ kez `E_INVALIDARG (0x80070057)` ile reddediliyor.
  2. `slot 57` (`DeserializeGraphicsPipelineStateX` — native RDNA2 graphics PSO'ları) önce `native_hashes.txt` bulamıyor, fallback'te `fspx_gfx` boş olduğu için 17+ kez reddediliyor.
  3. `slot 55` (`CreateDerivedPipelineState`) taban PSO reddedildiği için `base PSO has no kept stream` ile düşüyor.
- **Sonuç:** `PresentX` geçse bile native RDNA2 shader kullanan UI/sahne geçişleri çizilemeyebilir (siyah/eksik kare riski).

**İstenen İş:**
1. `D:\6_ios_menu\shaders\spirv\` içine eksik **`native_hashes.txt`** dosyasını üret/ekle.
2. `D:\6_ios_menu\shaders\spirv\index.json` ve karşılık gelen çevirileri **`fspx` / `fspx_compute`** (slot 67) ve **`fspx_gfx`** (slot 57) girişlerini kapsayacak şekilde yeniden üret.
   - İlk açılışta cihazın aradığı örnek `slot 57` `kind-6` sha256'ları (tamamı `engine.log`'dan):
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
3. Yeni eklenen `fspx` / `fspx_compute` / `fspx_gfx` shader'larının **MSL karşılıklarını** `D:\6_ios_menu\shaders\cas\` ve `D:\6_ios_menu\shaders\manifest.tsv` içine dahil et (iOS'ta runtime shader derleyici kapalı olduğu için her SPIR-V'nin önceden üretilmiş `.msl` girişi `manifest.tsv`'de bulunmalı).
4. `tools/lan_serve.py` üzerinden Wi-Fi Sync ile telefona gönder.

---

### 2. [P1 / İLERİ DÖNÜK] Metal PSO Derleme Varyantları

İlk gerçek çizim PSO'ları derlenmeye başladığında karşılaşacağımız bilinen MSL paket eksikleri:
1. **Integer render-target output varyantları (`main0_o<code>`)**: `build_ios_shaders.py` şu an bunları üretmiyorsa integer RT'ye yazan fragment shader'lar Metal PSO derlemesinde reddedilecek.
2. **Dual-source blend (`dual`)**: iOS'ta dual-source pixel shader varyantı eksikse ilgili blend PSO'ları başarısız olur.
3. **Mesh shader (`split64` / `mesh_as_compute`)**: Apple A15 GPU (`mesh=1`) destekliyor ancak `split64`/`mesh_as_compute` varyantı bekleyen mesh PSO'ları varsa paket içinde hazır olmalı.

---

### 3. Doğrulama Kriteri (Wi-Fi Sync + Test Sonrası)

- Telefonda `Documents/game/shaders/spirv/native_hashes.txt` mevcut olmalı.
- Yeni `engine.log` içinde:
  - `[rt] d3d12: ... translated shaders (... fspx, ... fspx_compute, ... fspx_gfx, ...)` satırında `fspx` / `fspx_compute` / `fspx_gfx` sayıları `0` olmamalı.
  - `slot 57 needs native_hashes.txt` uyarısı kaybolmalı.
  - `slot 67 call N failed with 0xffffffff80070057` ve `slot 57 ... no translated graphics stage in fspx_gfx` hataları düşmeli/sıfırlanmalı.
