# MPF300T için ilk deneme tasarımı

Bir LED iki kez kısa yanar, bekler, yeniden başlar (yaklaşık 1,7 saniyede bir). Saat olarak FPGA'nın içindeki osilatörü
kullanır, yani kartta kullandığı **tek pin LED'dir**.

> Bu tasarım **Libero ile henüz derlenmedi**: Verilog benzetimle, betik Libero komutlarının taklidiyle denendi.
> Karta yüklemek, FPGA'daki eski tasarımı siler.

## DAT dosyasını üretmek

1. `led.v` ve `olustur.tcl` dosyalarını boşluk ve Türkçe harf içermeyen bir klasöre koy, örneğin `C:\led`.
2. `olustur.tcl` dosyasını Not Defteri ile aç, baştaki üç satırı doldur:
   - `CIP`: çipin üstünde yazan parça adı, örneğin `MPF300T-1FCG1152E`
   - `LED_PIN`: LED'in bağlı olduğu FPGA pini (kartın şemasından)
   - `LED_VOLT`: o pinin bankasının gerilimi (şemada VDDI)
3. Libero'da **Project > Execute Script** ile `olustur.tcl` dosyasını çalıştır. İlk seferde osilatör çekirdeğini indirmek için
   internet gerekir.
4. Aynı klasörde `led.dat` oluşur. Onu kartın sayfasına bırak.

**Lisans:** Libero lisanssız çalışmaz, ama ücretsiz **Silver** lisansı `MPF300T-1FCG1152E`, `MPF300T-1FCG484E`,
`MPF300TS-1FCG1152I`, `MPF300TS-1FGG484I` ve `MPF300TS-FGG484I` parçalarını kapsar
([Libero 12.5 sürüm notları](https://coredocs.s3.amazonaws.com/Libero/12_5_0/Tool/libero_soc_v12_5_release_notes.pdf)). Diğer
MPF300T'ler için ücretli lisans gerekebilir.

**Paket adını doğru yaz** (`FCG1152`, `FCG784`, `FCG484`, `FCVG484`, `FCSG536`). Pinlerin yeri pakete bağlıdır, IDCODE ise
paketi göstermez: programlayıcı yanlış paketi fark edemez.

**LED pinini tahmin etme.** Yanlış pin, karttaki başka bir çipin çıkışıyla çakışabilir.

MPF300-EVAL-KIT (`FCG1152`) için LED4 `F22` pinindedir
([Microchip'in örnek projesi](https://github.com/Mi-V-Soft-RISC-V/PolarFire-Eval-Kit)). O proje bu pini Libero'nun
varsayılanı olan 1,8 V ile kullanır.
