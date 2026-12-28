# WJTAG: PolarFire için kablosuz JTAG programlayıcı

Waveshare ESP32-S3-LCD-1.28 kartı, Libero'dan alınan `.dat` dosyasını tarayıcıdan alır ve
PolarFire FPGA'yı (MPF300T) JTAG üzerinden kendi başına programlar. Durum yuvarlak ekranda görünür.
Aynı kart, OpenOCD ile STM32 gibi hedefler için CMSIS-DAP programlayıcı olarak da çalışır.

![Ekran görüntüleri](docs/ekran.png)

> **Durum:** Emülatörde ve simüle edilen bir FPGA ile denendi. Gerçek kartta ve gerçek bir
> MPF300T'de henüz denenmedi. Aşağıdaki sırayı izle.

## 1. Bağlantı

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
3. FPGA kartı kendi beslemesiyle çalışsın. Kabloları 10-15 cm'den uzun yapma.
4. Kartta gömülü FlashPro varsa JTAG hattını dış konnektöre çevir. MPF300-EVAL-KIT'te dış konnektör
   J32, seçim jumper'ı J28'dir (1-2 kapalı: gömülü FlashPro5). Kendi kartının kılavuzundan doğrula.

Konnektör sırası [Microchip DirectC](https://github.com/microchip-fpga/directc) belgesindendir; kendi
kartının şemasıyla karşılaştır.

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
   ile **DAT** biçiminde dışa aktar.
2. Bilgisayarı ekrandaki Wi-Fi ağına bağla ve tarayıcıda ekrandaki adresi aç: <http://192.168.4.1>
3. **FPGA'yı bul**'a bas. Hiçbir şey yazmaz; kabloların doğru olduğunu gösterir. Bu adım başarılı
   olmadan devam etme.
4. `.dat` dosyasını seç ve **Karta yükle**. Dosya kartta kalır, sonraki açılışta yeniden yüklemek gerekmez.
5. **Programla**. MPF300 için birkaç dakika sürmesi beklenir (tahmin). Bu sırada beslemeyi kesme.
   Wi-Fi kopsa bile işlem sürer: dosya karttadır.

Bilmen gerekenler:

- **İlk denemelerde güvenlik ayarı (kilit, özel anahtar) içeren bitstream kullanma.** Bu ayarlar
  FPGA'yı kalıcı olarak kısıtlayabilir.
- DirectC'deki `zeroize` işlemleri bilerek dışarıda bırakıldı: anahtarları, biri de cihazı kalıcı olarak yok eder.
- Yarıda kalan bir programlama FPGA'yı boş bırakır; yeniden programlamak yeterli olmalıdır.
- Libero ve FlashPro Express bu kartı programlayıcı olarak görmez; SmartDebug da çalışmaz.
- Dosya en fazla 14 MB olabilir. MPF300 dosyası yaklaşık 9,3 MB'tır; MPF500 sığmaz.

### Hata olursa

| Mesaj | Ne yapmalı |
|---|---|
| FPGA bulunamadı, okunan `FFFFFFFF` | TDO bağlı değil, FPGA beslemesiz ya da TRST aşağı çekili |
| FPGA bulunamadı, okunan `00000000` | TDO kısa devre ya da yanlış pine bağlı |
| FPGA bulunamadı, başka bir değer | Kabloları kısalt, GND'yi güçlendir, TCK hızını düşür |
| Yanlış FPGA dosyası | Libero'da seçili cihaz farklı; ES (mühendislik örneği) ile üretim dosyaları da uyuşmaz |
| Programlama başarısız | Günlükteki `ERROR_CODE` satırına bak; gürültüde TCK hızını düşür |

TCK sınırı 2 MHz'tir. Değiştirmek için `sdkconfig.board_ws_s3_lcd_1_28` dosyasına
`CONFIG_DIRECTC_TCK_KHZ=500` gibi bir satır ekleyip yeniden derle.

## 4. OpenOCD (STM32 ve diğer hedefler)

Wi-Fi desteği (`cmsis-dap backend tcp`) OpenOCD 0.12.0'da **yok**; güncel geliştirme sürümü gerekir.

- **Windows:** <https://github.com/openocd-org/openocd/releases/tag/latest> altındaki
  `...-w64-mingw32.tar.gz` dosyası.
- **Linux / macOS:** kaynaktan derle:

```bash
git clone https://github.com/openocd-org/openocd && cd openocd && ./bootstrap && ./configure && make -j4 && sudo make install
```

### Kullanım

SWD için yalnızca TCK (SWCLK), TMS (SWDIO) ve GND gerekir. nRESET H1.9'da (GPIO21), hedef seri portu
H1.5 (TX, GPIO34) ve H1.3'tedir (RX, GPIO35). FPGA programlanırken OpenOCD bağlanamaz, tersi de geçerlidir.

1. Karta güç ver. Ekranda **Hazır** yazınca bilgisayarı ekrandaki ağa, ekrandaki şifreyle bağla.
2. Hedefe bağlan (örnek: STM32F1, SWD):

```bash
openocd -c "set TRANSPORT swd" -f host/wireless-jtag.cfg -f target/stm32f1x.cfg
```

3. Yazılım yükle:

```bash
openocd -c "set TRANSPORT swd" -f host/wireless-jtag.cfg -f target/stm32f1x.cfg -c "program firmware.elf verify reset exit"
```

`TRANSPORT` verilmezse JTAG kullanılır. Hedefe göre `target/` altındaki dosyayı değiştir.
JTAG zincirinde ne olduğunu görmek için hedef dosyası vermeden:

```bash
openocd -f host/wireless-jtag.cfg -c "init; scan_chain; shutdown"
```

## 5. Ev/iş ağına bağlama

Kendi ağı açıkken bilgisayar internetsiz kalır. Var olan ağı kullanmak için seri konsola
(USB, 115200 baud) şunu yaz:

```
wifi "ag adi" "parola"
```

Sonra **BOOT düğmesini 1,5 saniye basılı tut, "Bırak" yazınca bırak.** Kart yeniden başlar ve ağa
bağlanır; yeni IP ekranda görünür. OpenOCD'ye bu IP'yi ver:

```bash
openocd -c "set PROBE 192.168.1.50" -f host/wireless-jtag.cfg -f target/stm32f1x.cfg
```

Aynı hareket kartı yeniden kendi ağına döndürür. Şifre yanlışsa da kurtarma yolu budur.

## Diğer portlar

| Port | İşlev |
|---|---|
| 80 | FPGA programlama sayfası |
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

Donanım gerektirmez. FPGA testi, Microchip'in özgün programı ile bu portu aynı sanal FPGA'ya bağlar ve
bütün JTAG bitlerini karşılaştırır:

```bash
git clone https://github.com/microchip-fpga/directc /tmp/directc && test/fpga/run_tests.sh /tmp/directc
```

## Kaynak ve lisans

[bkuschak/cmsis_dap_tcp_esp32](https://github.com/bkuschak/cmsis_dap_tcp_esp32) (commit `a5b0652`,
Apache-2.0) üzerine kuruludur. Özgün kod ilk commit'te değiştirilmeden durur. Eklenenler: kart
ayarları (`sdkconfig.board_ws_*`), ekran ve düğme (`status_display.c`, `status_ui.c`), rastgele
Wi-Fi şifresi (`wifi.c`) ve durum okuma (`cmsis_dap_tcp.c`). FPGA algoritması:
[Microchip JTAG DirectC](https://github.com/microchip-fpga/directc) (MIT, `components/directc/vendor`). Yazı tipleri: Montserrat ve
Font Awesome 5 Free (SIL OFL 1.1, lisansları `main/fonts` içinde).

Pinler [NuttX kart belgesinden](https://nuttx.apache.org/docs/latest/platforms/xtensa/esp32s3/boards/esp32s3-ws-lcd128/index.html),
ekran pinleri ayrıca [Waveshare tablosundan](https://www.waveshare.com/wiki/ESP32-S3-LCD-1.28) kontrol edildi.
