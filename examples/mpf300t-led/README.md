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

**LED pinini tahmin etme.** Yanlış pin, karttaki başka bir çipin çıkışıyla çakışabilir.

MPF300-EVAL-KIT için LED4 `F22` pinindedir
([Microchip'in örnek projesi](https://github.com/Mi-V-Soft-RISC-V/PolarFire-Eval-Kit)). O proje bu pini Libero'nun
varsayılanı olan 1,8 V ile kullanır.
