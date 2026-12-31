# WJTAG: kablosuz JTAG programlayıcı

Waveshare ESP32-S3-LCD-1.28 kartını Wi-Fi üzerinden çalışan genel bir **JTAG** programlayıcıya çevirir. Durum yuvarlak
ekranda görünür. İki kullanım yolu var: tarayıcıda <http://wjtag.local> sayfası veya bilgisayarda OpenOCD.

| Hedef | Web sayfası | OpenOCD |
|---|---|---|
| **Microchip PolarFire** (MPF300T) | DAT, STAPL, SVF | DAT (`host/polarfire.cfg`) |
| **Xilinx** 7 serisi, UltraScale | BIT (geçici veya kalıcı), MCS, SVF | BIT, kalıcı flash için BIN (`host/xilinx.cfg`) |
| **STM32** F1, F2, F3, F4, F7, G4, L4 | HEX, ELF, BIN | HEX, ELF, BIN, hata ayıklama |
| **Diğer STM32'ler ve ARM işlemciler** (H7, L1, U5, H5, WB...) | – | HEX, ELF, BIN, hata ayıklama |
| **Diğer FPGA ve CPLD'ler** (Intel, Lattice, Gowin...) | SVF, STAPL | Çipe göre |

STM32 **F0, G0, L0 ve C0** çiplerinde JTAG yoktur, bu yüzden bu kartla programlanamazlar.

![Web arayüzü](docs/arayuz.png)

![Kartın ekranı](docs/ekran.png)

> **Durum:** Bütün işlemler emülatörde, simüle edilen PolarFire, Xilinx ve STM32 çipleriyle denendi. Gerçek donanımda kart
> açıldı ve bir MPF300T'nin IDCODE'u okundu (`5F8131CF`). Gerçek bir çipe **yazma henüz denenmedi**. Aşağıdaki sırayı izle.

## 1. Bağlantı

Bütün hedefler aynı JTAG pinlerini kullanır. Aynı anda yalnızca bir hedef bağla.

### PolarFire

| Sinyal | ESP32 kartı, H1 pini (GPIO) | FPGA kartı, 10 pinli JTAG konnektörü |
|---|---|---|
| TCK | 17 (GPIO15) | 1 |
| TMS | 15 (GPIO16) | 5 |
| TDI | 13 (GPIO17) | 9 |
| TDO | 11 (GPIO18) | 3 |
| TRST | 7 (GPIO33) | 8 |
| GND | 20 | 2 ve 10 |
| – | bağlama | 6 (VJTAG), 4 ve 7 |

Bağlamadan önce:

1. **VJTAG'ı ölç** (konnektör pin 6 ile GND arası, FPGA kartı açıkken). **3,3 V olmalı.** 1,8 V veya
   2,5 V ise arada seviye dönüştürücü olmadan bağlama: ESP32'nin 3,3 V'u FPGA'ya zarar verebilir.
2. **H1.18 pini USB 5 V'tur ve TCK'nin tam karşısındadır.** H1'in yönünü GND ve 5 V'u ölçerek doğrula.
3. FPGA kartı kendi beslemesiyle çalışsın. Kabloları 10-15 cm'den uzun yapma. ESP32 kartını hedefin 3,3 V'undan
   beslemek istersen **H2.4 (3V3)** ve H2.2 (GND) pinlerini kullan, VSYS'yi değil. Hat en az 500 mA verebilmeli.
   Bu kablo takılıyken USB'yi ve pili takma.
4. Kartta gömülü FlashPro varsa JTAG hattını dış konnektöre çevir. MPF300-EVAL-KIT'te dış konnektör
   J32, seçim jumper'ı J28'dir (1-2 kapalı: gömülü FlashPro5). Kendi kartının kılavuzundan doğrula.

Deneyecek tasarımın yoksa: [`examples/mpf300t-led`](examples/mpf300t-led), LED yakan küçük bir Libero projesi.

Konnektör sırası [Microchip DirectC](https://github.com/microchip-fpga/directc) belgesindendir; kendi
kartının şemasıyla karşılaştır.

### STM32 ve Xilinx

| Sinyal | ESP32 kartı, H1 pini (GPIO) | STM32 pini | Xilinx 14 pinli konnektör |
|---|---|---|---|
| TCK | 17 (GPIO15) | PA14 | 6 |
| TMS | 15 (GPIO16) | PA13 | 4 |
| TDI | 13 (GPIO17) | PA15 | 10 |
| TDO | 11 (GPIO18) | PB3 | 8 |
| GND | 20 | GND | 3, 5, 7, 9, 11, 13 |
| TRST | 7 (GPIO33) | PB4, isteğe bağlı | yok |
| NRST | 9 (GPIO21) | NRST, **bağla** | yok |
| – | bağlama | 3,3 V | 2 (VREF) |

- **VREF 3,3 V olmalı.** Bazı Xilinx kartlarında JTAG 1,8 V veya 2,5 V'tur: seviye dönüştürücü olmadan bağlama.
- Xilinx kartlarının çoğunda konnektör farklıdır (Digilent kartlarında 6 pinli). Pin adlarını kendi kartının şemasından al.
- **STM32'de NRST'yi bağla.** CubeMX ile üretilen programlar çoğunlukla JTAG pinlerini kapatır. Kart o zaman çipi NRST ile
  durdurup programlar. CubeMX'te *SYS > Debug* ayarını **JTAG** yapmak da olur.
- Üzerinde ST-Link olan kartlarda (Nucleo, Discovery) ST-Link'i jumper'larla ayır.

## 2. Firmware'i karta yükleme

Hazır dosya: `firmware/ws_s3_lcd_1_28.bin`, adres `0x0`.

**Tarayıcıdan:** Chrome veya Edge'de <https://espressif.github.io/esptool-js/> sayfasını aç, *Connect*
ile seri portu seç, adrese `0x0` yaz, dosyayı seç ve *Program*'a bas.

**Komut satırından:**

```bash
pip install esptool
```

```bash
esptool --chip esp32s3 --baud 921600 write-flash 0x0 firmware/ws_s3_lcd_1_28.bin
```

Kart bulunamazsa BOOT'u basılı tutup RESET'e bas, sonra yeniden dene. Bu dosya kayıtlı Wi-Fi
ayarlarını siler ve yeni bir şifre üretilir. Dokunmatik sürümde (ESP32-S3-**Touch**-LCD-1.28)
`ws_s3_touch_lcd_1_28.bin` kullanılır; JTAG aynı GPIO'lardadır.

## 3. FPGA'yı programlama

1. Libero SoC'de tasarımı tamamla, *Design Flow > Handoff Design for Production > Export Bitstream*
   ile dışa aktar. MPF300 için **DAT** seç (aşağıdaki tabloya bak).
2. Bilgisayarı ekrandaki Wi-Fi ağına bağla ve tarayıcıda <http://wjtag.local>
   adresini aç. Bu adres kart hangi ağda olursa olsun aynıdır. Açılmazsa ekrandaki IP'yi yaz (kartın kendi
   ağında hep <http://192.168.4.1>).
3. **Aygıtı bul**'a bas. Zincirdeki çiplerin üreticisini ve IDCODE'unu gösterir. Hiçbir şey yazmaz; kabloların doğru olduğunu gösterir. Bu adım başarılı
   olmadan devam etme.
4. Dosyayı seç veya sayfaya bırak: hemen karta yüklenir, FPGA'ya yazılmaz. Dosya kartta kalır, sonraki
   açılışta yeniden yüklemek gerekmez.
5. **Programla ve doğrula**: kart FPGA'yı bulur, dosyanın ona uyduğunu kontrol eder, programlar ve
   doğrular (STAPL'da PROGRAM, varsa VERIFY). MPF300 için birkaç dakika sürmesi beklenir (tahmin). Bu
   sırada beslemeyi kesme. Wi-Fi kopsa bile işlem sürer: dosya karttadır.

**Xilinx** için aynı adımlar geçerlidir, dosya olarak Vivado'nun `.bit` dosyasını bırak. Kart çipi bulur, dosyanın o çip için
olduğunu kontrol eder, yükler, CRC'ye ve DONE bitine bakar. **.bin adresi** satırının yerindeki seçim tasarımın nereye
gideceğini belirler:

- **Geçici:** FPGA'nın kendisine. Saniyeler sürer, güç kesilince silinir. Spartan-7, Artix-7, Kintex-7, Virtex-7 ve tek parçalı
  Kintex/Virtex UltraScale çipleri.
- **Kalıcı:** FPGA'nın yanındaki SPI flash'a. Kart önce FPGA'ya küçük bir köprü tasarımı yükler, flash'ı siler, yazar, geri okuyup
  karşılaştırır ve FPGA'yı flash'tan başlatır. Köprüler kartın içinde: bütün Artix-7'ler, XC7S25, XC7S50, XC7K70T, XC7K160T ve
  XC7K325T. Diğerleri için 5. bölümdeki `xilinx_flash`. FPGA kartının mod jumper'ları (M2:M0) SPI'da olmalı.

`.mcs` dosyaları her zaman kalıcı yazılır. Zynq ve birden çok çipli zincirler sayfadan yüklenmez.

### Dosya türleri

| Tür | Nasıl çalışır | MPF300 için |
|---|---|---|
| **DAT** | Microchip'in DirectC kodu kartta çalışır | **Önerilen.** Yaklaşık 9 MB, karta sığar |
| **BIT**, **MCS** | Tarayıcı derler, kart çalıştırır | Yalnızca Xilinx |
| **STAPL** (`.stp`) | Tarayıcı derler, kart çalıştırır. Düğmeler dosyadaki PROGRAM, VERIFY, DEVICE_INFO ve ERASE işlemlerini çalıştırır, kalanlar listededir | Metin olarak sığmaz, derlenince yaklaşık 9 MB olur ve sığar |
| **SVF** | Tarayıcı derler | Sığmaz: çalışırken bilgisayardan gönderilir. Wi-Fi 25 saniyeden uzun koparsa yarıda kalır |

SVF hazır olmayı bekleyemez, yalnızca sabit süre bekler; hata olunca da nedenini söylemez. Bu yüzden
PolarFire'da DAT veya STAPL kullan. SVF ve STAPL başka üreticilerin aygıtlarında da çalışır.

### JTAG hızı ve SPI

Varsayılan hız **SPI, 5 MHz**'tir (Libero'nun STAPL dosyalarındaki 4 MHz'e yakın). Veri baytlarını
ESP32'nin SPI3 kontrolcüsü gönderir; TMS ve kalan bitler yine GPIO'dur (PolarFire
programlarken saatlerin yaklaşık %80'i SPI'dan geçer). **GPIO** seçeneklerinde bütün pinleri işlemci sürer.

SPI'da kart her işlemden önce aynı deneme verisini hem GPIO hem SPI ile zincirden geçirip karşılaştırır.
Fark varsa hızı yarıya indirir, 1 MHz'te de olmazsa GPIO'ya döner. Gerçekten kullanılan hız sayfada
ve kartın çıktısının ilk satırında yazar. SPI yolu gerçek donanımda henüz denenmedi: sorun çıkarsa GPIO'yu dene.
Libero dosyalarına göre MPF300T'nin TCK sınırı 25 MHz'tir.

STAPL ve SVF dosyaları kendi hız sınırını da koyabilir; kart ikisinden düşük olanı kullanır. İncelenen Libero
STAPL dosyasında bu sınır 4 MHz'tir. Günlükte `Dosyanın hız sınırı` satırında görünür. DAT'ta böyle bir sınır yoktur.

### Bilmen gerekenler

- **İlk denemelerde güvenlik ayarı (kilit, özel anahtar) içeren bitstream kullanma.** Bu ayarlar
  FPGA'yı kalıcı olarak kısıtlayabilir.
- `zeroize` işlemleri bilerek dışarıda bırakıldı (STAPL dosyalarındakiler de): anahtarları, biri de cihazı
  kalıcı olarak yok eder. SVF içeriği denetlenemez: yalnızca güvendiğin SVF dosyasını çalıştır.
- Yarıda kalan bir programlama FPGA'yı boş bırakır; yeniden programlamak yeterli olmalıdır.
- Libero ve FlashPro Express bu kartı programlayıcı olarak görmez; SmartDebug da çalışmaz.
- Kartta 14 MB yer var. MPF500'ün DAT dosyası sığmaz.

### Hata olursa

| Mesaj | Ne yapmalı |
|---|---|
| FPGA bulunamadı, okunan `FFFFFFFF` | TDO bağlı değil, FPGA beslemesiz ya da TRST aşağı çekili |
| FPGA bulunamadı, okunan `00000000` | TDO kısa devre ya da yanlış pine bağlı |
| FPGA bulunamadı, başka bir değer | Kabloları kısalt, GND'yi güçlendir, hızı düşür |
| Yanlış FPGA dosyası | Libero'da seçili cihaz farklı; ES (mühendislik örneği) ile üretim dosyaları da uyuşmaz |
| Programlama başarısız | Günlükteki `ERROR_CODE` satırına bak; gürültüde hızı düşür |
| TDO beklenenden farklı (SVF) | Günlükte dosyanın satır numarası, beklenen ve okunan değer var |

## 4. STM32'yi programlama

1. <http://wjtag.local> sayfasında hedef olarak **STM32 (JTAG)** seç.
2. **STM32'yi bul**'a bas. Hiçbir şey yazmaz; çipin adını, flash boyutunu ve okuma korumasını gösterir.
3. HEX, ELF veya BIN dosyasını seç veya sayfaya bırak. BIN dosyası adres taşımaz: yazılacağı yer **.bin** kutusundaki
   adrestir (normalde `0x08000000`). Kutuyu dosyayı seçmeden önce doldur.
4. **Programla ve doğrula**: yalnızca kullanılan sayfalar silinir, yazılır ve geri okunup karşılaştırılır. Sonra STM32
   yeniden başlar.

| Mesaj | Ne yapmalı |
|---|---|
| STM32 bulunamadı | Kabloları, GND'yi ve beslemeyi kontrol et, NRST'yi bağla. F0, G0, L0 ve C0'da JTAG yoktur |
| Bu çip desteklenmiyor | OpenOCD kullan (5. bölüm): H7, L1, U5, H5, WB, WL ve diğerleri |
| Okuma koruması açık | STM32CubeProgrammer ile kaldır. Bu, flash'ı siler |
| Dosya flash'a sığmıyor | Dosya başka bir çip için derlenmiş ya da BIN adresi yanlış |
| Doğrulama başarısız, JTAG bağlantısı koptu | Kabloları kısalt, hızı düşür |

Kart, seçenek baytlarına (option bytes) hiç dokunmaz: koruma ne açabilir ne kaldırabilir. F2, F4 ve F7 için besleme en az
2,7 V olmalıdır. İki bankalı bölünmüş F42x (1 MB) ve F76x flash düzenleri desteklenmez, kart bunu yazmadan söyler.

STM32'de de JTAG, SPI ile sürülür ve hız 3. bölümdeki gibi seçilir.

## 5. OpenOCD (diğer hedefler ve hata ayıklama)

Wi-Fi desteği (`cmsis-dap backend tcp`) OpenOCD 0.12.0'da **yok**; güncel geliştirme sürümü gerekir.

- **Windows:** <https://github.com/openocd-org/openocd/releases/tag/latest> altındaki
  `...-w64-mingw32.tar.gz` dosyası.
- **Linux / macOS:** kaynaktan derle:

```bash
git clone https://github.com/openocd-org/openocd && cd openocd && ./bootstrap && ./configure && make -j4 && sudo make install
```

### PolarFire'ı OpenOCD ile programlama

Web sayfası açmadan, tek komutla. OpenOCD dosyayı karta gönderir, FPGA'yı kart programlar:

```bash
openocd -f host/polarfire.cfg -c "pf_identify"
```

```bash
openocd -f host/polarfire.cfg -c "pf_program C:/proje/tasarim.dat"
```

`pf_program` önce FPGA'yı bulur, dosyanın ona uygun olduğunu kontrol eder, programlar ve doğrular. Sorun olursa
FPGA'ya yazmadan durur. Yolda Windows'ta da `/` kullan. Kart ev/iş ağındaysa başa `-c "set PROBE 192.168.1.50"`
ekle. Komut bitince OpenOCD kapanır; her seferinde tek komut ver. Diğer komutlar dosyanın başında yazar.

`pf_svf tasarim.svf`, dosyayı OpenOCD'nin kendi SVF oynatıcısıyla çalıştırır. Doğru çalışır ama her blok için ağda
bir gidiş-dönüş gerekir: MPF300'de yaklaşık bir saat (emülatör ölçümünden tahmin). OpenOCD'de PolarFire için
`program` veya `flash` komutu yoktur.

### Xilinx'i OpenOCD ile programlama

`.bit` dosyasını web sayfasından geçici veya kalıcı yükleyebilirsin. OpenOCD, sayfada olmayan çipler ve otomatikleştirmek için gerekir.

```bash
openocd -f host/xilinx.cfg -c "xilinx_identify"
```

```bash
openocd -f host/xilinx.cfg -c "xilinx_program C:/proje/tasarim.bit"
```

`xilinx_program` çipi bulur, dosyanın o çip için olduğunu kontrol eder, yükler ve FPGA'nın DONE bitini okur. Tasarım
**güç kesilince silinir**. Kalıcı olması için FPGA'nın yanındaki SPI flash'a yaz:

```bash
openocd -c "set PROXY C:/proje/bscan_spi_xc7a35t.bit" -f host/xilinx.cfg -c "xilinx_flash C:/proje/tasarim.bin"
```

Köprü dosyasını çipine göre [quartiq/bscan_spi_bitstreams](https://github.com/quartiq/bscan_spi_bitstreams) deposundan al.
BIN dosyasını Vivado'da *Generate Memory Configuration File* ile (veya `write_cfgmem -format bin`) üret. Varsayılan aile 7
serisidir. UltraScale için başa çipin adını ekle: `-c "set CHIP XCKU040"`. Diğer aileler dosyanın başında yazar. Zynq ve birden çok çipli
zincirler hazır komutlarla çalışmaz.

Vivado'nun kendisi bu kartı programlayıcı olarak görmez.

### İşlemciler: yükleme ve hata ayıklama

Hedef seri portu H1.5 (TX, GPIO34) ve H1.3'tedir (RX, GPIO35). Web sayfası programlama yaparken OpenOCD bağlanamaz,
tersi de geçerlidir.

1. Karta güç ver. Ekranda **Hazır** yazınca bilgisayarı ekrandaki ağa, ekrandaki şifreyle bağla.
2. Hedefe bağlan (örnek: STM32F1):

```bash
openocd -f host/wireless-jtag.cfg -f target/stm32f1x.cfg
```

3. Yazılım yükle:

```bash
openocd -f host/wireless-jtag.cfg -f target/stm32f1x.cfg -c "program firmware.elf verify reset exit"
```

Hedefe göre `target/` altındaki dosyayı değiştir.
JTAG zincirinde ne olduğunu görmek için hedef dosyası vermeden:

```bash
openocd -f host/wireless-jtag.cfg -c "init; scan_chain; shutdown"
```

## 6. Ev/iş ağına bağlama

Kendi ağı açıkken bilgisayar internetsiz kalır. Var olan ağı kullanmak için seri konsola
(USB, 115200 baud) şunu yaz:

```
wifi "ag adi" "parola"
```

Sonra **BOOT düğmesini 1,5 saniye basılı tut, "Bırak" yazınca bırak.** Kart yeniden başlar ve ağa
bağlanır; yeni IP ekranda görünür, web sayfası yine <http://wjtag.local> adresindedir. OpenOCD'ye bu IP'yi ver:

```bash
openocd -c "set PROBE 192.168.1.50" -f host/wireless-jtag.cfg -f target/stm32f1x.cfg
```

Aynı hareket kartı yeniden kendi ağına döndürür. Şifre yanlışsa da kurtarma yolu budur.

## Diğer portlar

| Port | İşlev |
|---|---|
| 80 | Programlama sayfası |
| 4441 | CMSIS-DAP (OpenOCD) |
| 4442 | Hedefin seri portu (115200, `uart` komutuyla değişir) |
| 4440 | Konsol (`help` yaz) |

Bu bağlantılarda parola yoktur: aynı ağdaki herkes hedefe erişebilir. Yalnızca güvendiğin ağda kullan.

## Kendin derlemek

ESP-IDF v6.0.2 ile:

```bash
export IDF_PRESET=board_ws_s3_lcd_1_28
```

```bash
idf.py build flash monitor
```

## Testler

Donanım gerektirmez; hepsi sanal bir FPGA veya STM32 kullanır.

```bash
git clone https://github.com/microchip-fpga/directc /tmp/directc && test/fpga/run_tests.sh /tmp/directc
```

Microchip'in özgün programı ile bu portu karşılaştırır: GPIO ve SPI ile bütün JTAG bitleri aynı olmalı.

```bash
test/player/run_tests.sh
```

SVF/STAPL derleyicisini (`main/web/loader.js`) ve karttaki oynatıcıyı (`components/player`) sınar, bozuk
programları da dener. MPF300T için Libero'dan alınmış bir `.stp` dosyası verilirse onu da çalıştırır. Dosya biçimi:
[docs/program-format.md](docs/program-format.md).

```bash
test/stm32/run_tests.sh
```

STM32 programlayıcısını (`components/stm32`) ve HEX/ELF/BIN dönüştürücüsünü 33 çip türünde sınar. Sanal STM32'nin
kendisi de OpenOCD'nin sürücüleriyle sınanır: `test/stm32/openocd_check.sh <openocd> <tcl klasörü>`. `test/xilinx/run_tests.sh` BIT
dosyalarını, `test/xilinx/openocd_check.sh` Xilinx'in OpenOCD komutlarını sınar.

## Kaynak ve lisans

[bkuschak/cmsis_dap_tcp_esp32](https://github.com/bkuschak/cmsis_dap_tcp_esp32) (commit `a5b0652`,
Apache-2.0) üzerine kuruludur. Özgün kod ilk commit'te değiştirilmeden durur. Eklenenler: kart
ayarları (`sdkconfig.board_ws_*`), ekran ve düğme (`status_display.c`, `status_ui.c`), rastgele
Wi-Fi şifresi (`wifi.c`) ve durum okuma (`cmsis_dap_tcp.c`). FPGA algoritması:
[Microchip JTAG DirectC](https://github.com/microchip-fpga/directc) (MIT, `components/directc/vendor`). Yazı tipleri: Montserrat ve
Font Awesome 5 Free (SIL OFL 1.1, lisansları `main/fonts` içinde). Xilinx flash köprüleri:
[quartiq/bscan_spi_bitstreams](https://github.com/quartiq/bscan_spi_bitstreams) (MIT, `main/web/bridges`).

Pinler [NuttX kart belgesinden](https://nuttx.apache.org/docs/latest/platforms/xtensa/esp32s3/boards/esp32s3-ws-lcd128/index.html),
ekran pinleri ayrıca [Waveshare tablosundan](https://www.waveshare.com/wiki/ESP32-S3-LCD-1.28) kontrol edildi.
