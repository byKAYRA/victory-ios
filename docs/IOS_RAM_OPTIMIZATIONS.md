# iOS RAM ve Bellek Optimizasyon Rehberi (Risk Sınıflandırmalı)

> **Tarih:** 2026-12-25  
> **Hedef Cihaz:** iPhone 13 (Apple A15 Bionic, Apple8 GPU, `bc=0`, `mesh=1`, `arg_tier=2`, 6 çekirdek, **4 GB fiziksel RAM**, **0 MiB swap**, 16 KiB sayfa boyutu, iOS 27.2.1, SideStore + `GetMoreRam` + Madeira built-in JIT)  
> **Kapsam:** `game_scarlett_master.exe` (Series S profili) için `landing` ve ana menü aşamasında `phys_footprint` / `wired` / `DefaultMallocZone` / Metal GPU belleğini düşürmek ve `resident` çökmesini (`compressed 2,019 MiB -> resident 51 MiB`) önlemek üzere araştırılan **tüm** standart, orta seviye ve deneysel/sert optimizasyonların kanıta dayalı dökümü.  
> **Not:** Bu belge bir **araştırma ve referans yol haritasıdır**. `[skip ci]` ile kenara atılmıştır; listedeki maddeler Build C (`007de7e`) cihaz testinden sonra sırasıyla A/B testiyle uygulanacaktır.

---

## 1. Mevcut Durum & Bellek Tabanı

### 1.1 macOS vs. iPhone 13 Karşılaştırması

`engine/host/src/governor/STATUS.md:54-56` (macOS, `MallocMediumZone=0`, Series S, 24 GB RAM) ile cihaz loglarının (`pid 28524`, `avail_mb=2284`, governor bütçesi `2220 MiB`) karşılaştırması:

| Aşama | macOS (Final `E`, `MallocMediumZone=0`) | iPhone 13 (`pid 28524`, `4 GB`, `0 MiB` swap) | Fark / Anlamı |
|---|---:|---:|---|
| `landing` (`footprint`) | **4,073 MiB** | **2,237 MiB** | iOS zaten macOS'tan ~%45 daha küçük |
| Bütçe / Baskı | swap `5144/6144`, avail %63, load `12.7` | **%101** (`2237 / 2220 MiB`), **0 swap** | Sınır aşılınca iOS `2,019 MiB` sıkıştırıyor |
| `resident` | — | **`51 MiB`** | Agresif sıkıştırma yüzünden `load 259.5` |
| `first-run pages` | 5,893 MiB | *(henüz ulaşılmadı)* | Swap/pager olmadan 4 GB'ta kritik |
| `story load start` | 6,305 MiB | *(henüz ulaşılmadı)* | Ana menü hedefinin ötesinde |
| `world phase start` | 11,000 MiB | *(hedef dışı)* | Yalnızca menü hedefleniyor |

### 1.2 iPhone 13 (`pid 28524`) Bellek Kırılımı ve Mevcut Kod Durumu

- **`DefaultMallocZone`:** `271.2 MiB` kullanımda / `350.0 MiB` ayrılmış (`1,291,523` blok → **~`79 MiB` fragmentasyon/slack**).
  - Bilinen pay: `94.4 MiB` `XMemAlloc`.
  - Sahibi henüz kesinleşmemiş pay: **`177.1 MiB`** (yüksek ihtimalle `82,387` pipeline/PSO kaydı + guest/Metal metadata).
- **`imported title pages`:** `439 MiB (3,259 sayfa)`:
  - `slot-133 windows`: `720` adet, **`393 MiB`** (en büyüğü **`174.0 MiB`** / `178,176 KiB`).
  - `title textures in place`: `2` adet, `5 MiB`.
  - `pool chunks`: `0`.
- **Render Targets & Title Copies (Build A sonrası):** `render targets` `285 → 151 MiB` (UAV lazy backing sayesinde), `title copies` `49 MiB`, `rt-alias placed 0 (0 MiB)`.
- **Mevcut iOS Env Ayarları (`engine/host/src/main.cpp:1546-1609`):**
  - `LEONIDA_CONSOLE_PROFILE=series-s`, `LEONIDA_TITLE_MEMORY_MB=1024`, `LEONIDA_HEAP_GUARD_MB=4`, `LEONIDA_ARENA_MB=96`, `LEONIDA_XMEM_CONTIG_SLACK_MB=16`
  - `GTA6RT_METAL_TITLE_POOL=0`, `GTA6RT_UPSCALER=bilinear`, `GTA6RT_METAL_TSHARP_SCAN=0`, `GTA6RT_METAL_BINDLESS_WIDE=0`, `LEONIDA_CONSOLE_VSHARP_MEMO=0`
  - `GTA6RT_METAL_DEFER_STREAMED_TITLES=1`, `GTA6RT_METAL_BC_MIP_DROP=2`, `GTA6RT_METAL_TITLE_BACK_MB=48`, `GTA6RT_METAL_REPLACED_RELEASE_S=2`
  - `GTA6RT_FEX_TSO=0`, `GTA6RT_FEX_MULTIBLOCK=0`, `GTA6RT_ISA_MWAITX_MIN_US=1000`
- **`ios/VictoryiOS/Info.plist:25-29`:** Şu an yalnızca `MallocMediumZone=0` ayarlı (`MallocSpaceEfficient`, `MallocLargeCache`, `MallocNanoZone` yok).
- **`setPurgeableState` kullanımı:** `engine/` ağacında **0 adet**.
- **`engine/os/src/vm.cpp:664-667`:** Yalnızca `MADV_FREE_REUSABLE` (`MADV_FREE` fallback); `MADV_PAGEOUT` veya `VM_PURGABLE_VOLATILE` yok.
- **`engine/shims_core/src/xmem.cpp`:** Yalnızca anonim bellek (`gta6rt_vm_reserve` / `gta6rt_vm_commit` / `gta6rt_vm_alias`); dosya destekli (disk-backed) swap pager yok.

---

## 2. Başarısız / Geri Alınan Deney Notu (Tekrarlamayın)

### ❌ `LEONIDA_SLOT133_IMPORT="0"` (Build B, `5534339`, `pid 29402`)

- **Ne denendi:** `engine/host/src/main.cpp:1582` içinde tüm `slot-133` import'ları kapatıldı (`LEONIDA_SLOT133_IMPORT="0"`).
- **Ne oldu:** Splash sonrası anında çöktü. Oyun `178,176 KiB` (**`174.0 MiB`**) boyutundaki tek büyük `slot-133` buffer'ı gölge (shadow) kopya yoluna düşürdü; bu buffer `96 MiB` GPU arenasını aştı ve 48 farklı shader-VA denemesinde süreç belleğiyle çakıştı (`overlaps memory of this process`) → `E_OUTOFMEMORY` (`0x8007000e`) → oyunda `EXCEPTION_BREAKPOINT` (`0x1419f4f58`).
- **Aksiyon:** Build C (`007de7e`) içinde geri alındı. Bundan sonra `slot-133` yalnızca **seçici boyut eşiği** ile (Tablo #2 / Bölüm 4.2) sınırlandırılmalıdır.

---

## 3. Özet ve Risk Sınıflandırma Tablosu

| # | Optimizasyon | Risk Seviyesi | Hedef Bellek Alanı | Tahmini Kazanç | Öncelik / Durum |
|---|---|---|---|---|---|
| 1 | `MallocSpaceEfficient=1` + `MallocLargeCache=0` | 🟢 Düşük | `DefaultMallocZone` slack (`79 MiB`) | `30–70 MiB` | **Planlandı (1. sıra)** |
| 2 | Seçici `slot-133` import (boyut eşiği) | 🟢 Düşük | Küçük `slot-133` pencereleri (`719` adet) | `50–219 MiB` (VA/wired/import) | **Planlandı (2. sıra)** |
| 3 | `MallocNanoZone=0` (A/B test) | 🟢 Düşük | `1.29M` küçük blok fragmentasyonu | `10–40 MiB` | **Planlandı (A/B)** |
| 4 | `GTA6RT_METAL_TITLE_IN_PLACE=0` (A/B test) | 🟢 Düşük | Linear 2D `title textures in place` | `5 MiB` (büyüme koruması) | **Planlandı (A/B)** |
| 5 | `REPLACED_RELEASE_S` + Governor `action a` + `FEX_MAXINST` | 🟢 Düşük | Değiştirilmiş view'lar / JIT önbelleği | `10–50 MiB` | **Kısmen aktif (`2s`, `MAXINST` boş)** |
| 6 | Metal `setPurgeableState(.volatile)` | 🟡 Orta | `render targets` (`151 MiB`) & `title copies` (`49 MiB`) | `40–150 MiB` baskı altı | **Planlandı** |
| 7 | `madvise(..., MADV_PAGEOUT)` | 🟡 Orta | Aktif ama soğuk anonim sayfalar | `resident` rahatlatma | **Planlandı** |
| 8 | `PsoStreamRecord` / pipeline metadata budama & diske taşma | 🟡 Orta | `177.1 MiB` tanımsız `DefaultMallocZone` | `50–120 MiB` | **Planlandı (yüksek etki)** |
| 9 | `FEXCore` `FOZ` disk cache / `CodeBuffer` sınırı & eviction | 🟡 Orta | JIT kod önbelleği & çeviri belleği | `20–80 MiB` | **Planlandı** |
| 10 | `GTA6RT_METAL_TITLE_EVICT_FRAMES` + `fmix32` overlay | 🟡 Orta | Kullanılmayan `title copies` (`49 MiB`) | `15–40 MiB` (menüde küçük, sonra büyük) | **Upstream'de hazır (OFF)** |
| 11 | `movies.rpf` → `.rpftoc` LAN streaming | 🟡 Orta | Video içeriği (`%98.8` sıfırlanmış `.vvfs`) | RAM nötr/küçük; Bink2 düzeltmesi | **Menü sonrasına ertelendi** |
| 12 | User-space disk-backed swap pager (`tmp/xmem-swap.bin`) | 🔴 Yüksek / Sert | `xmem` soğuk sayfaları (`~1,100 MiB` touched) | **`500–900 MiB` `phys_footprint`** | **Deneysel (uzun vadeli)** |
| 13 | `VM_PURGABLE_VOLATILE` (`mach_vm_purgable_control`) | 🔴 Yüksek / Sert | Yeniden üretilebilir scratch/cache | `30–150 MiB` anlık düşüş | **Deneysel** |
| 14 | Özel allocator (`rpmalloc` / `mimalloc`) | 🔴 Yüksek / Sert | `DefaultMallocZone` (`1.29M` blok) | `30–80 MiB` | **Madde 1–3 yetersiz kalırsa** |
| 15 | `increased-memory-limit` tavan notu (bilgilendirme) | ⚪ Tavan | Entitlement üst sınırı | `0 MiB` (zaten aktif) | **Uygulanmış (`avail_mb=2284`)** |
| 16 | Oyun içi `settings block`: `768×432` render ölçeği (`silvex`) | 🟡 Orta | Ekran boyutlu `render targets` (`151 MiB`) | `~2.8×` piksel düşüşü (menü sonrası RT) | **Referans (Bölüm 8.2)** |
| 17 | `MTLBinaryArchive` devre dışı bırakma + utility log kuyruğu (`silvex`) | 🟢 Düşük | Pipeline kuyruğu / `submit_lock` takılmaları | RAM nötr; stall koruması | **Referans (Bölüm 8.3–8.4)** |

---

## 4. 🟢 Düşük Risk (Güvenli, Hızlı A/B Testleri)

### 4.1 `Info.plist` `LSEnvironment`: `MallocSpaceEfficient=1` ve `MallocLargeCache=0`

- **Açıklama:** Apple'ın açık kaynak `libmalloc` kütüphanesi, süreç başlangıcında `LSEnvironment` üzerinden okunan bu iki ortam değişkeniyle bellek alanına (footprint) karşı daha agresif davranır. `MallocSpaceEfficient=1`, içte `aggressive_madvise_enabled=true` modunu açarak boşalan sayfaları çekirdeğe daha hızlı iade eder; `MallocLargeCache=0` ise serbest bırakılan büyük malloc bloklarını gelecekteki çağrılar için önbellekte tutmak yerine (`large_cache_enabled=0`) hemen bırakır.
- **Kanıt:**
  - `ios/VictoryiOS/Info.plist:25-29` içinde şu an **yalnızca** `MallocMediumZone=0` var; diğer iki bayrak eksik.
  - `pid 28524` logunda `DefaultMallocZone`: `271.2 MiB` kullanımda / `350.0 MiB` ayrılmış (`79 MiB` boşta tutulan slack / fragmentasyon).
  - Kaynak: `apple-oss-distributions/libmalloc` (`src/malloc.c`, `aggressive_madvise_enabled`, `large_cache_enabled`).
- **Uygulama Yolu:** `ios/VictoryiOS/Info.plist` içindeki `LSEnvironment` sözlüğüne ekle:
  ```xml
  <key>MallocSpaceEfficient</key>
  <string>1</string>
  <key>MallocLargeCache</key>
  <string>0</string>
  ```
- **Beklenen Kazanç:** `DefaultMallocZone` slack'inde `~30–70 MiB` düşüş ve ani tahsis tepelerinde daha düşük `phys_footprint`.
- **Sıkıntılar / Riskler:** Çok sık `malloc`/`free` yapan sıcak döngülerde hafif CPU / `madvise` syscall artışı. Menüye giden yolda CPU'dan çok RAM darboğaz olduğundan risk/getiri oranı son derece iyidir.
- **Önerilen Öncelik / Durum:** **En yüksek öncelik (Build D).**

---

### 4.2 Seçici `slot-133` Host-Buffer Import (Boyut Eşiği)

- **Açıklama:** Xbox `slot 133` (`create_buffer_at_host_address`), oyunun kendi bellek sayfalarını Metal `bytesNoCopy` buffer ile doğrudan GPU'ya açar. Build B'de tamamen kapatmak `174 MiB` boyutundaki dev buffer'ın `96 MiB` arenaya sığmaması yüzünden çökmeye yol açtı. Bunun yerine yalnızca büyük buffer'ları (ör. `>= 64 MiB`) import edip küçük olan `719` pencereyi kontrol altında tutan / shadow yoluna yönlendiren bir boyut eşiği (`LEONIDA_SLOT133_IMPORT_MIN_MB`) eklenebilir.
- **Kanıt:**
  - `engine/d3d12_metal/shims/d3d12_metal_device.cpp:9214-9235` (`create_host_buffer`) şu an yalnızca ikili (açık/kapalı) `LEONIDA_SLOT133_IMPORT=0` kontrolüne sahip; boyut eşiği yok.
  - `pid 28524`: `slot-133 windows: 720 (393 MiB; largest 174.0 MiB)`. Yani tek bir pencere hariç kalan **`719` pencere toplam `~219 MiB`** tutuyor.
  - `pid 29402`: `178,176 KiB` (`174.0 MiB`) buffer gölge yola düşünce `96 MiB` arena / shader-VA çakışması ile `E_OUTOFMEMORY` verdi.
- **Uygulama Yolu:**
  1. `d3d12_metal_device.cpp:9214` içine `LEONIDA_SLOT133_IMPORT_MIN_MB` (ve/veya `slot-133` dağılımını yazdıran census: `>=64 MiB`, `16–64 MiB`, `<16 MiB` adet/bayt) ekle.
  2. Önce `64 MiB` eşiğiyle `174 MiB` buffer'ı import'ta tut, küçük `719` pencerenin gerçekten shadow kopya ile kaç MiB `phys_footprint` / `wired` değiştirdiğini ölç.
  3. **Kritik muhasebe notu:** `bytesNoCopy` sayfaları zaten guest RAM'inde olduğundan shadow kopya bazen CPU→GPU **ikinci** kopya oluşturup footprint'i artırabilir! Bu yüzden körlemesine açmak yerine mutlaka `wired` + `footprint` + `GPU Metal` üçlüsü ayrı ölçülmeli.
- **Beklenen Kazanç:** Gereksiz `wired` GPU pinlemesinde azalma (`50–219 MiB` wired pencere) veya shader-VA parçalanmasında rahatlama.
- **Sıkıntılar / Riskler:** Shadow yolu `96 MiB` arenayı doldurursa `E_OUTOFMEMORY` riski vardır; dolayısıyla `min_mb` eşiği **tek başına** değil, `shadow arena` doluluk logu ile birlikte A/B test edilmelidir.
- **Önerilen Öncelik / Durum:** **Öncelik 2 (önce boyut histogramı logla, sonra eşikle A/B).**

---

### 4.3 `Info.plist`: `MallocNanoZone=0` (A/B Test)

- **Açıklama:** macOS/iOS `libmalloc`, 256 bayt altındaki nesneleri sabit ayrılmış `Nano` zone'a yerleştirir. Çok sayıda küçük tahsis/silme yapan emülatör + shader araçlarında `Nano` zone sayfası tam boşalmadıkça çekirdeğe geri verilemez ve parçalanmaya yol açabilir.
- **Kanıt:**
  - `pid 28524`: `DefaultMallocZone` içinde **`1,291,523` blok** (ortalama blok boyutu yalnızca `~220 bayt`!) — `Nano` zone'un ana hedef aralığı.
  - `ios/VictoryiOS/Info.plist:25-29` içinde `MallocNanoZone` ayarı yok (varsayılan açık).
- **Uygulama Yolu:** `Info.plist` `LSEnvironment` içine `<key>MallocNanoZone</key><string>0</string>` ekleyip `MallocSpaceEfficient=1` + `MallocLargeCache=0` açıkken tek değişkenli A/B testi yap.
- **Beklenen Kazanç:** Küçük blok fragmentasyonunda `10–40 MiB` olası tasarruf.
- **Sıkıntılar / Riskler:** Küçük nesne tahsislerinde `Tiny` magazine yoluna düşüldüğü için hafif CPU gecikmesi olabilir; bazen `Tiny` zone daha fazla metadata overhead'i üretebildiği için **yalnızca ölçümle** tutulmalıdır.
- **Önerilen Öncelik / Durum:** **A/B Testi (Bölüm 4.1'den sonra).**

---

### 4.4 `GTA6RT_METAL_TITLE_IN_PLACE=0` (A/B Test)

- **Açıklama:** Doğrusal (linear) 2D oyun dokularını (`>= 64 KiB`, `GTA6RT_METAL_IN_PLACE_MIN_KB`) kopyalamadan doğrudan guest belleğinden Metal dokusuna sarar (`make_in_place`). Şu an etkisi küçük olsa da menü / UI dokuları açıldığında kaç sayfanın `wired` kaldığını izole etmek için temiz bir deney anahtarıdır.
- **Kanıt:**
  - `engine/d3d12_metal/shims/d3d12_metal_device.cpp:10035-10044`: `GTA6RT_METAL_TITLE_IN_PLACE=0` desteği kodda zaten mevcut.
  - `pid 28524`: `title textures in place: 2 (5 MiB)`.
- **Uygulama Yolu:** `engine/host/src/main.cpp` içinde geçici olarak `ios_set_env("GTA6RT_METAL_TITLE_IN_PLACE", "0");` ile B/C matrisi ölçümü (`SLOT133` sabitken) al.
- **Beklenen Kazanç:** Şu an `~5 MiB` `wired` azalması (ileride UI texture'ları büyürse daha anlamlı).
- **Sıkıntılar / Riskler:** Kopyalanan texture için ikinci bir GPU backing alanı gerekirse toplam `footprint` artabilir; yalnızca ölçümle doğrulanmalıdır.
- **Önerilen Öncelik / Durum:** **Düşük (izole ölçüm amaçlı).**

---

### 4.5 `GTA6RT_METAL_REPLACED_RELEASE_S`, Governor `action a` ve `GTA6RT_FEX_MAXINST` Ayarları

- **Açıklama:** Kodda zaten hazır olan üç düşük riskli ince ayar:
  1. `GTA6RT_METAL_REPLACED_RELEASE_S` (şu an `2` sn): Üzerine yeni kaynak yazılmış eski Metal view'ları daha çabuk serbest bırakır (`1` veya `0` saniye test edilebilir).
  2. Governor `action a` (eviction): `pid 28524` logunda `evictable 0` görünüyor — yani governor baskıyı gördüğü halde tahliye edebileceği bir kategori kayıtlı değil. Metal kaynak / PSO archive / title copy kaynaklarını governor'a `evictable` olarak bildirmek gerçek baskı yanıtını açar.
  3. `GTA6RT_FEX_MAXINST`: FEXCore bir JIT bloğuna derlenen maksimum x86 komut sayısını sınırlar (`engine/isa/fexcore/fexcore_backend.cpp:875`), dev çeviri geçici bellek tepelerini ve blok boyutunu frenler.
- **Kanıt:**
  - `engine/host/src/main.cpp:1591`: `GTA6RT_METAL_REPLACED_RELEASE_S="2"`.
  - `engine/d3d12_metal/shims/d3d12_metal_device.cpp:7701-7705` ve `15441-15474`.
  - `engine/isa/fexcore/fexcore_backend.cpp:875`: `CONFIG_MAXINST` kancası aktif, ama iOS'ta henüz değer atanmamış.
  - `pid 28524`: `evictable 0`.
- **Uygulama Yolu:** `REPLACED_RELEASE_S=1`, `GTA6RT_FEX_MAXINST=200` (veya `500`) A/B denemesi; governor tarafında tahliye edilebilir cache'lerin (özellikle idle `title copies`, kapatılabilir `MTLB` arşivleri) callback bağlantısı.
- **Beklenen Kazanç:** `10–50 MiB` (büyük kazanç esas olarak governor tahliye bağlandığında).
- **Sıkıntılar / Riskler:** `REPLACED_RELEASE_S` çok kısa (`0`) tutulursa GPU'da hâlâ kullanılan bir kaynağı erken bırakmamak için fence/retention güvenliği doğrulanmalı. Düşük `MAXINST` değeri JIT dispatcher geçişini artırarak CPU'yu biraz yavaşlatabilir.
- **Önerilen Öncelik / Durum:** **Kısmen aktif (`REPLACED_RELEASE_S=2`), genişletme planlandı.**

---

## 5. 🟡 Orta Risk (Kod Değişikliği Gerektiren Ölçülü Optimizasyonlar)

### 5.1 Metal `setPurgeableState(.volatile)` (Render Targets & Title Copies)

- **Açıklama:** Metal kaynaklarını (`id<MTLTexture>`, `id<MTLBuffer>`, `id<MTLHeap>`) kullanılmadıkları sırada `MTLPurgeableStateVolatile` olarak işaretlemek, iOS Jetsam eşiğine yaklaşıldığında çekirdeğin bu kaynakların içeriğini süreci öldürmeden sessizce boşaltmasına (`MTLPurgeableStateEmpty`) izin verir. Kaynak tekrar gerektiğinde `MTLPurgeableStateNonVolatile` ile geri alınır; eğer dönüş değeri `Empty` ise oyun belleğinden yeniden doldurulur (title copies) veya yeniden çizilir (scratch RT).
- **Kanıt:**
  - `engine/` dizininde `setPurgeableState` için yapılan taramada **0 eşleşme** bulundu (hiç kullanılmıyor).
  - `pid 28524`: `render targets: 151 MiB`, `title copies: 49 MiB` — toplam **`200 MiB`** Metal kaynağı.
  - Apple Metal dokümantasyonu: `volatile` state, `phys_footprint` hesabını düşürmenin en temiz GPU-native yoludur (özellikle iOS 4 GB cihazlarda).
- **Uygulama Yolu:**
  1. Önce yalnızca **kaynak içeriği geri üretilebilen** `title copies` (`49 MiB`) üzerinde dene: CPU belleğindeki kaynak hâlâ sağlam olduğu için `Empty` dönerse `upload` ile yeniden doldurulabilir.
  2. İkinci adımda hiç okunmamış/tamamen üzerine yazılacak (`LoadActionDontCare`) scratch `render targets` ve UAV olmayan eski RT'ler için son N kare boyunca kullanılmayanları `.volatile` yap.
  3. `mtl_memory.mm` / `mtl_texture.mm` içine yardımcı sarmalayıcı (`set_purgeable(bool)`) ve census'a `volatile_mb` / `purged_empty_count` sayaçları ekle.
- **Beklenen Kazanç:** Bellek baskısı altında Jetsam'dan kaçınarak `40–150 MiB` efektif rahatlama.
- **Sıkıntılar / Riskler:** GPU'da bir kaynak aktifken (henüz submit edilmemiş veya tamamlanmamış command buffer) yanlışlıkla `.volatile` yapılırsa bozuk görüntü / GPU hatası oluşur. `Empty` dönüşünü kontrol etmeden kullanmak siyah/çöp dokulara neden olur.
- **Önerilen Öncelik / Durum:** **Yüksek (Orta risk katmanında 1. sıra).**

---

### 5.2 `madvise(..., MADV_PAGEOUT)` ile Soğuk Anonim Sayfaları Sıkıştırma/Boşaltma

- **Açıklama:** `engine/os/src/vm.cpp:664-667` şu an yalnızca `MADV_FREE_REUSABLE` kullanıyor. `MADV_FREE_REUSABLE` yalnızca artık **değiştirilmemiş / serbest (free)** kabul edilen sayfalar için işe yarar ve çekirdek ancak ağır baskı anında devreye girer. Darwin/XNU'daki `MADV_PAGEOUT` ise hâlâ veri tutan ama yakın zamanda dokunulmayacak soğuk anonim sayfaları proaktif olarak compressor/pageout kuyruğuna göndererek sıcak çalışma kümesi (`resident`) için fiziksel sayfa açar.
- **Kanıt:**
  - `engine/os/src/vm.cpp:664-667`: sadece `MADV_FREE_REUSABLE` (`MADV_FREE` fallback) mevcut.
  - `pid 28524`: iOS `2,019 MiB` sıkıştırdığında `resident` **`51 MiB`** seviyesine çöktü ve `load 259.5` oldu (rastgele/sıcak sayfalar da sıkıştırıldığı için thrashing).
- **Uygulama Yolu:**
  - Önce hangi iOS SDK sürümünde `MADV_PAGEOUT` makrosu olduğunu kontrol et (`#ifdef MADV_PAGEOUT`, gerekirse `madvise(a, len, MADV_PAGEOUT)` — Darwin kernel'de destek/izin davranışını cihazda doğrula; sandbox altında `EINVAL`/`EPERM` dönerse logla ve fallback bırak).
  - Yalnızca soğuk olduğu bilinen bölgelerde (ör. yükleme sonrası terk edilen init arena'ları, eski shader çeviri scratch sayfaları, erişilmeyen `xmem` blokları) çağır.
- **Beklenen Kazanç:** `phys_footprint`'i tek başına çok düşürmez (iOS'ta `0 MiB` swap var, sıkıştırılmış sayfalar hâlâ footprint'tedir), ancak **sıcak sayfaların `resident` kalmasını** sağlayarak `load 259.5` thrashing'ini azaltır.
- **Sıkıntılar / Riskler:** Sıkıştırılmış bellek iOS'ta hâlâ RAM'de yaşadığı için **gerçek `phys_footprint` çözümü değildir** (asıl footprint düşüşü için Bölüm 6.1 gerekir). Yanlış (sıcak) bölgede çağrılırsa decompress CPU faturası artırır.
- **Önerilen Öncelik / Durum:** **Orta (cihazda syscall desteğini doğrulamak şart).**

---

### 5.3 `PsoStreamRecord` ve Pipeline Metadata Budama / Diskten Okuma

- **Açıklama:** `pid 28524` logunda `gov` tablosunda **`82,387` pipeline kaydı** bulunuyor ve `DefaultMallocZone`'daki **`177.1 MiB`** tanımsız alanın en güçlü şüphelilerinden biri bu devasa PSO / stream record / hash tablosu metadata'sıdır. Menü ve açılış aşaması yalnızca birkaç grafik ve ~160–300 compute pipeline'a ihtiyaç duyar; 3D açık dünyaya ait on binlerce kayıt bellekte canlı tutulmak zorunda değildir.
- **Kanıt:**
  - `pid 28524`: `DefaultMallocZone` `271.2 MiB` kullanımda (`94.4 MiB` `XMemAlloc` + **`177.1 MiB` tanımsız**); `82,387` pipeline kaydı; `slot 57` yalnızca `11,113` ok / `4,869` failed, `0` gereksiz dev RT/dünya pipeline'ı.
  - `Mandy-MacOS/d3d12_vulkan/REVIEW-round3-pixels.md:28-35`: ilk UI ekranı (`ACCOUNT PICKER`) yalnızca **`2` grafik** + **`159–285` compute** pipeline ile geliyor.
  - 3. Yapay Zeka İncelemesi (6. madde): `DefaultMallocZone`'daki `+52 MiB / 24,019 blok` (~`2.2 KiB`/blok) sıçraması tam olarak PSO metadata / guest nesnesi boyut profiliyle örtüşüyor.
- **Uygulama Yolu:**
  1. Önce küçük bir `ALLOC_CENSUS` sayacıyla (`guest_xmem`, `engine_pso`, `metal_objc`, `shader_library`, `upscale`) `177.1 MiB`'ın gerçek sahibini kanıtla.
  2. Eğer `PsoStreamRecord` / descriptor cache büyük pay çıkarsa:
     - `PsoStreamRecord` ham baytlarını RAM'de tutmak yerine **hash → dosya offset** dizini tutup yalnızca derleme anında diskten (`pread`) oku.
     - Derlenmiş `MTLRenderPipelineState` / `MTLComputePipelineState` oluştuğu anda ara AST/reflection/desc yapılarını `.clear(); shrink_to_fit()` ile serbest bırak (`mtl_pipeline.mm` zaten MSL `source_` için bunu yaptı ve ~145 MiB kazandı!).
     - Kullanılmayan `PsoStreamRecord` kayıtlarını LRU ile tahliye et.
- **Beklenen Kazanç:** `50–120 MiB` doğrudan `DefaultMallocZone` ve `phys_footprint` kazancı.
- **Sıkıntılar / Riskler:** Diskten `pread` yaparken soğuk PSO derleme anında küçük gecikme; indeks yapısı değiştirilirken hash çakışması ve yaşam süresi (use-after-free) hatalarına dikkat edilmeli.
- **Önerilen Öncelik / Durum:** **Yüksek (önce census doğrulaması, sonra budama).**

---

### 5.4 `FEXCore` `FOZ` Disk Cache / `CodeBuffer` Sınırları ve Eviction

- **Açıklama:** FEXCore, x86-64 → ARM64 JIT çeviri sırasında hem kod önbelleği (`CodeBuffer`) hem de ara IR / lookup verisi tüketir. iOS tarafında `DISABLEL2CACHE=1` + `MAX_L1_ENTRIES=128K` (272 MiB/thread → 2 MiB/thread) ve `MULTIBLOCK=0` zaten uygulandı. Bir sonraki adım, `CodeBuffer` büyümesine üst sınır/eviction koymak ve mümkünse disk tabanlı `FOZ` / ön-derleme önbelleği ile soğuk açılıştaki çeviri RAM tepelerini düşürmektir.
- **Kanıt:**
  - `AGENT_A_NOTES.md:23-25`: `1beb33a` ile `LookupCache` `272 MiB/thread → 2 MiB/thread` indirildi.
  - `engine/host/src/main.cpp:1607`: `GTA6RT_FEX_MULTIBLOCK=0` zaten açık.
  - GitHub / FEXCore dokümantasyonu: `FOZ` / `CacheObjectCode` disk önbelleği bellek tepesini düşürüp tekrar açılışları hızlandırır, ancak eski sürüm/binary eşleşmezliğinde stale cache riski taşır.
- **Uygulama Yolu:**
  1. `jit_helper.log` üzerinden `CodeBuffer` toplam ayrılmış/kullanılan MB bilgisini raporla.
  2. `MadeiraJITHelper` tarafından ayrılan `CodeBuffer` havuzu belli bir sınırı aşarsa soğuk blokların geri dönüşümü (flush/evict) veya `FOZ` kalıcı cache (SHA/sürüm anahtarlı) değerlendirilsin.
- **Beklenen Kazanç:** `20–80 MiB` (aktif JIT bloğu yoğunluğuna bağlı).
- **Sıkıntılar / Riskler:** iOS'ta **stale-entry temizliği** zorunludur (oyun veya motor sürümü değişince çökme yapar). Ayrıca Madeira JIT helper ile RX/RW sayfa izin senkronizasyonu (`dual-mapping`) hataya çok açıktır; dikkatli uygulanmalıdır.
- **Önerilen Öncelik / Durum:** **Orta (önce `CodeBuffer` gerçek MB ölçümü).**

---

### 5.5 `GTA6RT_METAL_TITLE_EVICT_FRAMES` + `fmix32` Overlay

- **Açıklama:** Upstream `Mandy-MacOS` dalında Round 16'da geliştirilen ve varsayılanı kapalı (`OFF`) olan hazır bir özellik: GPU shader'ları bir dokuya eriştiğinde `fmix32` tablo buffer'ına damga (`stamp`) vurur; son `<n>` karede hiç kullanılmamış ve hiçbir console heap slot'unda `T#` kaydı kalmamış `title copy` dokuları serbest bırakılır ve tekrar damgalandığında guest belleğinden yeniden doldurulur.
- **Kanıt:**
  - `engine/d3d12_metal/STATUS.md:31-46`: `fmix32` rebuild `2,325 / 2,325` ok, `0 / 150,000` probetest hatası.
  - `engine/d3d12_metal/shims/d3d12_metal_device.cpp:15215-15261`: `GTA6RT_METAL_TITLE_EVICT_FRAMES` + `GTA6RT_METAL_DESC_STAMP=1` kontrolü kodda mevcut.
- **Uygulama Yolu:**
  1. `fmix32` + `REHASH_STAMP=1` ile shader overlay'ini iOS shader paketine üret (PC'de `D:\6_ios_menu`).
  2. `GTA6RT_METAL_DESC_STAMP=1` ve `GTA6RT_METAL_TITLE_EVICT_FRAMES=120` (ör. ~2 sn) ile cihazda test et.
  3. Census çıktısındaki `"title copies evicted"` alanını takip et.
- **Beklenen Kazanç:** `title copies` şu an `49 MiB` olduğu için menü aşamasında `15–40 MiB`; daha sonraki sayfalarda (first-run / story) çok daha büyük (`500+ MiB` ölçeğinde).
- **Sıkıntılar / Riskler:** Özel bir `fmix32` + stamp shader rebuild gerektirir (`D:\6_ios_menu` tarafında ekstra boyut ve işlem). Henüz upstream'de bile world A/B testi yapılmamıştır (`Owed` durumunda).
- **Önerilen Öncelik / Durum:** **Orta / 2. faz (first-run veya menü sonrası genişleme için ideal).**

---

### 5.6 `movies.rpf` → `.rpftoc` LAN Streaming

- **Açıklama:** Şu an telefonda bulunan `movies.rpf.vvfs` dosyasının `%98.8`'i sıfırla doldurulmuş durumdadır. Gerçek Bink2 açılış videoları eksik olduğundan video oynatma devreye girdiğinde boş/siyah içerik üretebilir. `tools/lan_serve.py` zaten range-request destekli olduğundan videolar gerçek ihtiyaç olduğunda LAN üzerinden stream edilebilir.
- **Kanıt:**
  - `engine.log` incelemesi: `BinkOpenWithOptions`, `MFStartup`, `MFCreateSourceReaderFromMediaSource` ve `xaudio2_9.dll` henüz **hiç çağrılmadı** (`0` çağrı).
  - İlk gerçek UI ekranı için video değil, `slot 67` (`fspx_compute`) shader'ları ve `present` zinciri gerekiyor.
- **Uygulama Yolu:** Ana menü / UI ekranı (`present #251` eşdeğeri) cihazda göründükten sonra `movies.rpf` range cache / LAN streaming açılacak ve `Bink2Scarlett.dll` çağrı yolu doğrulanacak.
- **Beklenen Kazanç:** RAM tarafında doğrudan büyük düşüş beklenmez (video decode geçici buffer'ı yönetilmeli); ancak eksik video kaynaklı olası siyah/bozuk geçişleri çözer.
- **Sıkıntılar / Riskler:** Video decode (Bink2 CPU decode) ekstra RAM ve CPU tüketir; menüye ulaşmadan açmak yalnızca teşhis gürültüsü yaratır.
- **Önerilen Öncelik / Durum:** **Ertelendi (ana menü karesinden sonra).**

---

## 6. 🔴 Yüksek Risk / Deneysel / Sert Yöntemler

### 6.1 User-Space Disk-Backed Swap Pager (`tmp/xmem-swap.bin`)

- **Açıklama:** iOS'ta işletim sistemi düzeyinde uygulama için disk swap **yoktur (`0 MiB` swap)**; `GetMoreRam` sonrasında bile `phys_footprint` sınırı `~2.2 GiB` civarındadır. `camhoc/Madeira` projesindeki `MADEIRA_SWAP_COVERAGE` (`classic` ≥8 MB, `blocks` ≥1 MB, `wide`, `broad` ≥4 MB, `tmp/madeira-swap.bin`) yaklaşımından esinlenerek, oyunun **`xmem` (`1,024 MiB` title memory)** soğuk 64 KiB sayfalarını flash diske (`tmp/xmem-swap.bin`) yazıp fiziksel RAM'den düşüren bir kullanıcı-alanı (user-space) swap pager yazılabilir.
- **Kanıt:**
  - `Mandy-MacOS/host/src/governor/STATUS.md:54-56`: `landing` aşamasında `title pool touched` ~`1,100 MiB`, `first-run` ~`5,893 MiB`, `story load` ~`6,305 MiB`. `0 MiB` swap ile 4 GB iPhone 13'te `first-run` ve sonrasına geçmek için **fiziksel footprint düşüren tek büyük kaldıraç** budur.
  - `engine/shims_core/src/xmem.cpp`: Şu an tamamen anonim bellek kullanıyor, dosya destekli pager yok.
  - **Kritik XNU / Apple Çekirdek Tuzağı:** Linux'tan farklı olarak XNU'da **`MAP_SHARED` ile dosya eşlenmiş ama kirli (dirty) sayfalar HÂLÂ `phys_footprint`'e sayılır!** Yani yalnızca `mmap(MAP_SHARED)` kullanmak `phys_footprint`'i **düşürmez**!
- **Uygulama Yolu (iki geçerli XNU mimarisi):**
  - **Yol A (`msync` + temizleme):** Sayfayı `msync(MS_SYNC)` ile diske yazıp ardından `madvise(..., MADV_DONTNEED)` veya `msync(..., MS_INVALIDATE)` ile sayfanın RAM'deki temiz kopyasını düşür (soğuk vnode clean page footprint'e sayılmaz).
  - **Yol B (`mprotect(PROT_NONE)` + `SIGSEGV` fault handler — daha kontrollü):**
    1. Arka plan pager thread'i, soğuk `64 KiB` `xmem` sayfalarını seçer (`dirty`/`access` bitleri veya `mincore`/soft-dirty takibiyle).
    2. `pwrite()` ile `tmp/xmem-swap.bin` içindeki slot'a yazar.
    3. Sayfaya `MADV_FREE_REUSABLE` (veya sıfırla/unmap-remap temiz) uygulayıp `mprotect(PROT_NONE)` ile korur (işaretli sayfa GPU'ya `bytesNoCopy` bağlı **olmamalıdır**!).
    4. Guest veya host bir sayfaya tekrar dokunduğunda `SIGSEGV` (veya Mach exception) handler devreye girer, `pread()` ile sayfayı geri yükler, `mprotect(PROT_READ|PROT_WRITE)` yapar ve yürütmeye devam eder.
- **Beklenen Kazanç:** **`~500–900 MiB` gerçek `phys_footprint` düşüşü** (`landing` ve özellikle `first-run` / `story load` aşamalarında oyunun 4 GB RAM'de hayatta kalmasını sağlayabilecek **tek** radikal yöntem).
- **Sıkıntılar / Riskler:**
  - **Çok yüksek karmaşıklık:** `FEXCore` + `MadeiraJITHelper` + iOS signal/Mach exception zinciriyle çakışma riski vardır (önceki `EXC_ARM_DA_ALIGN` deneyimi gibi `debugserver` / JIT helper'ın beklenmeyen fault'larda detach olma tehlikesi!).
  - **GPU `bytesNoCopy` yasağı:** Metal `slot-133` veya `title_in_place` tarafından `wired` tutulan sayfalar **asla** swap edilemez (aksi halde GPU hang / kernel panic / siyah veri).
  - **Flash (NVMe) yıpranması ve gecikme:** Yoğun sayfa thrashing'i hem takılma (stutter) hem de SSD yazma yükü yaratır; **yalnızca soğuk sayfalar** hedeflenmeli ve bir yazma hızı sınırı (rate limit) konmalıdır.
  - **Disk alanı:** `1–2 GiB` boş depolama alanı gerektirir.
  - **Çoklu iş parçacığı (Race):** İki thread aynı sayfaya aynı anda fault ettiğinde per-page kilit/state machine şarttır.
- **Önerilen Öncelik / Durum:** **Deneysel / Uzun Vadeli (Önce Düşük + Orta risk maddelerle menü görülsün; `first-run` / bellek tavanına çarpılırsa devreye alınsın).**

---

### 6.2 `VM_PURGABLE_VOLATILE` (`mach_vm_purgable_control`)

- **Açıklama:** XNU çekirdeğinin native purgeable bellek mekanizması (`mach_vm_allocate(..., VM_FLAGS_PURGABLE)` + `mach_vm_purgable_control(..., VM_PURGABLE_SET_STATE, &state)`). Linux'taki `MADV_DONTNEED`'den farklı olarak iOS'ta **anlık ve garanti edilmiş** bir `phys_footprint` düşüşü sağlar: çekirdek sayfayı bellek baskısında sessizce boşaltır (`VM_PURGABLE_EMPTY`).
- **Kanıt:**
  - `engine/os/src/vm.cpp` içinde `VM_PURGABLE` için **0 kullanım** var.
  - XNU / Apple bellek yönetimi: `phys_footprint` muhasebesi `VM_PURGABLE_VOLATILE` bölgelerini anında hariç tutar (Apple'ın kendi `NSCache` ve görüntü çözücülerinin kullandığı mekanizma).
- **Uygulama Yolu:**
  - **Yalnızca yeniden üretilebilir geçici alanlarda** kullan (BC yazılım decode scratch buffer'ları, geçici SPIR-V/MSL çeviri buffer'ları, yeniden indirilebilir LAN chunk cache).
  - Kullanmadan önce `VM_PURGABLE_NONVOLATILE` ile geri kilitle; dönen eski state `VM_PURGABLE_EMPTY` ise veriyi sıfırdan üret.
- **Beklenen Kazanç:** `30–150 MiB` anlık `phys_footprint` düşüşü (kullanılan scratch/cache hacmine göre).
- **Sıkıntılar / Riskler:**
  - **Asla** guest RAM (`xmem`), stack veya kritik engine heap'inde kullanılamaz — aksi halde çekirdek içeriği sessizce silip rastgele veri bozulmasına/çökmeye yol açar.
  - `vm_allocate` tabanlı yeni bir tahsis havuzu gerektirir (`malloc` içine doğrudan uygulanamaz).
- **Önerilen Öncelik / Durum:** **Deneysel (BC decode / shader scratch alanlarında izole prototip).**

---

### 6.3 Özel Bellek Ayırıcı (`rpmalloc` / `mimalloc`)

- **Açıklama:** `camhoc/Madeira`, iOS bellek fragmentasyonunu ve çoklu thread kilit çekişmesini azaltmak için `rpmalloc` kullanır. `pid 28524`'te `DefaultMallocZone` `1,291,523` blokla `79 MiB` slack tuttuğundan, engine/PSO/FEX tahsislerini `rpmalloc` veya `mimalloc` gibi sayfaları daha agresif iade eden bir allocator'a taşımak düşünülebilir.
- **Kanıt:**
  - `pid 28524`: `DefaultMallocZone` `271.2 MiB` kullanımda / `350.0 MiB` ayrılmış (`79 MiB` slack, `1.29M` blok).
  - `camhoc/Madeira`: `rpmalloc` kullanımı.
- **Uygulama Yolu:**
  - iOS sandbox içinde `malloc` sembollerini **global olarak** ezmek (`malloc`/`free`/`calloc`/`realloc` interpose) `Objective-C` / `Metal` / `UIKit` ile ciddi uyumsuzluk riski taşır.
  - Daha güvenli yol: Yalnızca `engine_pso`, `shader`, `d3d12_metal` gibi yoğun C++ alt sistemlerini özel bir `arena` / `mimalloc` / `rpmalloc` heap'ine bağlamak (`operator new` veya açık `pool`).
- **Beklenen Kazanç:** `30–80 MiB` fragmentasyon düşüşü ve daha deterministik tepe kullanımı.
- **Sıkıntılar / Riskler:** Global override yapıldığında `libSystem` / `Metal.framework` / `malloc_zone` raporları bozulabilir veya çift-free/yanlış-zone crash'leri çıkar. **Önce** Bölüm 4.1 (`MallocSpaceEfficient=1` + `MallocLargeCache=0`) ve Bölüm 4.3 (`MallocNanoZone=0`) denenmelidir.
- **Önerilen Öncelik / Durum:** **Düşük / Yedek (Bölüm 4.1 ve 4.3 yetersiz kalırsa).**

---

## 7. ⚪ Tavan / Bilgilendirme Notu

### 7.1 `increased-memory-limit` Üst Sınırı

- **Durum:** `GetMoreRam` ile `com.apple.developer.kernel.increased-memory-limit` zaten aktif; `engine.log` açılış satırı **`avail_mb=2284`** (`governor` bütçesi `2220 MiB`) olarak ölçülüyor.
- **Anlamı:** Jailbreak olmadan (jailed) 4 GB RAM'li iPhone 13 üzerinde işletim sisteminden alınabilecek **daha yüksek bir entitlement sınırı yoktur**. Bundan sonraki tüm ilerleme ya footprint düşürmekten (Bölüm 4–6) ya da disk-backed swap pager'dan (Bölüm 6.1) gelmek zorundadır.

---

## 8. Dış Referans Bulguları: `zidhuship/silvex` (`sahib453/WinMac`)

> **Uyumluluk Notu:** `zidhuship/silvex` doğrudan iOS'ta **çalışmaz**. Motoru `sahib453/WinMac` + **Wine (CrossOver 26.3.0)** + **Rosetta** + **Apple `D3DMetal.framework` (GPTK)** tabanlıdır (`NOTICE`, macOS 26.4+ gerektirir) ve özel `flow` frame generation yöntemi `apple10` (M5+) GPU ister. Ancak aynı Xbox Series oyunu üzerinde ölçülmüş aşağıdaki teknik bulgular ve yamalar `victory-ios` için doğrudan referans değerindedir.

### 8.1 `docs/performance.md` — Nelerin İşe Yaramadığının Kanıtı

- **Kanıt:** MacBook Air M5 (16 GB) üzerinde yapılan testlerde şu yöntemlerin `~11 GB` dünya belleğini **düşürmediği** raporlandı: daha küçük doku/buffer heap'leri, boşta bellek iadesi, en büyük mip seviyesini atma ve oyun içi arka plan thread'lerini geciktirme (toplam belleğin yaklaşık yarısı konsolun beklediği sabit bellek).
  - **iOS farkı:** Bizdeki `GTA6RT_METAL_BC_MIP_DROP=2` iOS'ta hâlâ anlamlıdır; çünkü A15 `bc=0` olduğu için yazılım BC decode dokuları `RGBA8`'e (`4–8×` daha büyük) şişirir.
- **Açılış bellek sınırı:** Oyun, render çözünürlüğü kendi ayırdığı bütçeyi aşarsa açılışta **kendini durduruyor** (ölçülen üst sınır: `~1280×720`, Ultra suda `1184×672`).

### 8.2 `Silvex/Profiles.swift` & `performance.patch` — `768×432` Render Ölçeği ve Pacing

- **Açıklama:** `Low Memory` profili, oyun içi `settings block` (`crates/winmac-game/src/hooks.rs`) üzerinden render çözünürlüğünü **`768×432`** (çıktı `720p`, `RAYS=0`, istenirse motion blur / vignette / heat haze kapalı, düşük trafik/kalabalık/görüş mesafesi) değerine indiriyor.
- **Beklenen Kazanç:** `1280×720 → 768×432` geçişi ekran boyutlu render target'larda **~`2.8×` piksel düşüşü** sağlar (iOS `render targets: 151 MiB` kaleminde menü sonrası işe yarayabilir). `performance.patch` içindeki `presentDrawable:afterMinimumDuration:` (kilit altında `sleep` yapmadan 30/40 Hz pacing) ise menü/oyun ekranına ulaşıldığında A15 ısınmasını dizginlemek için temiz bir kalıptır.
- **Sıkıntılar / Riskler:** Oyun içi ayar bloğu ofsetleri sürüme bağlıdır; `victory-ios`'taki `game_scarlett_master.exe` üzerinde doğrulanmadan yazılmamalıdır. Ayrıca Silvex'in kendisi bile şehirde `Low Memory` ile `10.4 GiB` (vs `10.3–11.2 GiB`) gördüğünü raporluyor — yani toplam RAM'den çok **GPU yükü ve RT bandını** rahatlatır.

### 8.3 `metal-cache.patch` — `MTLBinaryArchive` Kilit Uyarısı

- **Açıklama:** Bazı Apple GPU'larda mesh `MTLBinaryArchive` araması archive kilidini tutup tüm pipeline kuyruğunu durdurabiliyor; Silvex varsayılan olarak binary archive'ı kapatıp (`SILVEX_BINARY_ARCHIVE!=1`) yalnızca diskteki IR önbelleğini kullanıyor.
- **iOS Karşılığı:** `victory-ios`'ta `GTA6RT_METAL_ARCHIVE_DIR` ve `GTA6RT_METAL_ARCHIVE_CLOSE_S=15` açık. Eğer ileride pipeline kuyruğu takılması / deadlock gözlemlenirse binary archive aramasını kapatıp yalnızca `.metallib` / IR disk cache'iyle çalışmak denenebilir.
- **Risk:** Düşük (sadece soğuk açılışta yeniden derleme süresini uzatabilir).

### 8.4 `shader-progress.patch` & `NOTICE` — Yardımcı Log Kuyruğu ve Üst Kaynaklar

- **Ayrı log kuyruğu (`shader-progress.patch`):** `submit_lock` tutan present thread'i üzerinde senkron `fprintf`/`fflush` yapmak yerine ayrı bir `QOS_CLASS_UTILITY` serial `dispatch_queue` üzerinden yazmak (kuyrukta `>=8` satır bekliyorsa düşürmek) takılma riskini önler.
- **Üst kaynak referansı (`NOTICE`):** Oyun tarafı yamalar için `sahib453/WinMac` (PR `350, 375, 472, 508, 546, 584, 586, 590, 597, 598, 599, 600, 606, 608, 613, 616–619, 634, 635`) ve `autoclave73` (issue `468`, su dokusu) takip edilebilir.

---

## 9. Önerilen Uygulama Sırası

1. **Faz 1 — Hızlı & Güvenli (Build D):**
   - `Info.plist`: `MallocSpaceEfficient=1`, `MallocLargeCache=0` (Bölüm 4.1).
   - `ALLOC_CENSUS` ve `slot-133` boyut histogramı ekle (Bölüm 4.2 & 5.3 teşhisi).
   - Tek değişkenli A/B: `MallocNanoZone=0` (Bölüm 4.3), `REPLACED_RELEASE_S=1` / `FEX_MAXINST` (Bölüm 4.5).
2. **Faz 2 — Orta Risk, Yüksek Getiri:**
   - Metal `setPurgeableState(.volatile)` — önce `title copies`, sonra scratch `RT` (Bölüm 5.1).
   - `177.1 MiB` tanımsız `DefaultMallocZone` sahibine göre `PsoStreamRecord` budama / `pread` (Bölüm 5.3).
   - `MADV_PAGEOUT` desteği cihazda doğrulanıp soğuk bölgelerde denenecek (Bölüm 5.2).
   - `GTA6RT_METAL_TITLE_EVICT_FRAMES` + `fmix32` (Bölüm 5.5) ve `FEXCore` `CodeBuffer` sınırı (Bölüm 5.4).
   - Menü görüldükten sonra `movies.rpf` LAN streaming (Bölüm 5.6).
3. **Faz 3 — Sert / Deneysel (Gerekirse `first-run` / `story` için):**
   - `tmp/xmem-swap.bin` user-space swap pager (Bölüm 6.1).
   - `VM_PURGABLE_VOLATILE` izole scratch prototipi (Bölüm 6.2).
   - Alt sistem bazlı `rpmalloc`/`mimalloc` (Bölüm 6.3).

> **Muhasebe Kuralı (Tüm A/B Testleri İçin):** Her ölçümde **üç metrik ayrı raporlanmalıdır**: (1) Mantıksal kaynak baytı (`logical`), (2) Metal ayrılmış/resident baytı (`GPU Metal`), (3) Süreç fiziksel `phys_footprint` ve `wired` baytı. Aynı fiziksel sayfa iki kategoride sayıldığı için tasarruf rakamları doğrudan toplanmamalıdır.
