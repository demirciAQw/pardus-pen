# Pardus Kalem: Otomatik Ders Kaydı

Bu çatal, Pardus'un resmi **Pardus Kalem** (pardus-pen) uygulamasına
otomatik ders kaydı ekler. Arayüz ve bütün özellikler aynen korunur.
Öğretmen uygulamayı her zamanki gibi açar, yazar, siler ve kapatır.
Hiçbir düğmeye basması gerekmez.

## Ne yapar?

* **Her değişikliği zaman damgasıyla kaydeder.** Kalem çizgisi, silgi
  darbesi, şekil, yazı, geri al / ileri al, temizle ve sayfa değişimi ayrı
  birer olay olarak saklanır (milisaniye hassasiyetinde).
* **Silinen yazıyı kaybetmez.** Öğretmen tahtanın yarısını silip üzerine
  yazdığında, tahtanın *silinmeden önceki hali* otomatik olarak bir defter
  sayfası olur. Küçük düzeltmeler (bir kelimeyi silip yeniden yazmak) yeni
  sayfa oluşturmaz.
* **Ders ders ayırır.** Ders programı girilirse kayıtlar zil saatlerine göre
  bölünür ve ders adı otomatik yazılır ("Pazartesi 2. ders = Fizik").
  Girilmezse uzun aralarda (varsayılan 25 dk) yeni oturum başlar ve ders
  adı sonradan elle yazılabilir.
* **Defter oluşturur.** "Pardus Kalem Kayıtları" penceresinden bir dersin
  istenen tarih aralığındaki bütün sayfaları tek PDF olarak alınır.
* **Akıcıdır.** Arayüz iş parçacığı yalnızca görüntünün paylaşımlı bir
  kopyasını kuyruğa bırakır (kopyalama yok). Fark hesaplama, PNG sıkıştırma ve
  diske yazma düşük öncelikli (CPU nice 10, IO en düşük) ayrı bir iş
  parçacığında yapılır. Sadece değişen dikdörtgen kaydedilir.
* **Elektrik kesintisine dayanıklıdır.** Her olay hemen günlüğe eklenir ve
  en geç 5 saniyede bir diske zorla yazılır (`syncfs`). Oturum kapanmadan
  tahta kapansa bile kayıt okunur. Oturum kapatma, `kill` ve sistem kapanışı
  (SIGTERM/SIGHUP) düzgün kapatılır.
* **Diski doldurmaz.** Boş alan 1 GB'ın altına inerse kayıt duraklar.
  Gerekirse yalnızca 30 günden eski kayıtlar silinir.
* **Şeffaf (masaüstü üstü) modda** tahtaya yazı bittikten 3 sn sonra ekran
  görüntüsü de alınır (X11, en sık 10 sn'de bir). Böylece slayt/PDF üzerine
  yazılanlar defterde arka planıyla birlikte görünür. Kareli, çizgili,
  resimli ve PDF arka planlar da kaydedilir.

## Kayıtlar nerede?

```
~/Belgeler/Pardus Kalem Kayıtları/
├── ders-programi.txt               (ders saatleri ve ders adları)
├── kayit.log                       (uyarılar, ör. disk dolu)
└── 2026-12-24/
    └── 08-31-12/                   (bir ders oturumu)
        ├── session.json            (başlangıç, bitiş, tahta boyutu)
        ├── events.jsonl            (her satır bir değişiklik, zaman damgalı)
        ├── label.json              (ders adı, not, elle eklenen sayfalar)
        └── frames/                 (değişen bölgeler ve anahtar kareler, PNG)
```

`events.jsonl` örnek satır:

```json
{"seq":57,"t":1798704672311,"p":0,"k":"erase","x":0,"y":0,"w":1920,"h":120,"ink":40210,"add":0,"del":8400,"bg":31,"ov":40,"f":"frames/000057.png"}
```

`t` Unix zamanı (ms), `p` sayfa, `k` olay türü (`stroke`, `erase`, `shape`,
`text`, `select`, `undo`, `redo`, `clear`, `page`), `add`/`del` eklenen ve
silinen mürekkep pikseli sayısıdır. Tahta çok meşgulken art arda gelen kalem
çizgileri tek olayda birleşebilir. Bu durumda önceki çizgilerin zamanları
`ts` dizisinde saklanır, hiçbir yazı ve zaman damgası kaybolmaz.

## Ders programı

`ders-programi.txt` ilk çalıştırmada örnekle oluşturulur. Kayıtlar
penceresindeki **Ders programı** düğmesiyle de düzenlenebilir:

```
saatler   = 08:30-09:10, 09:20-10:00, 10:10-10:50, 11:00-11:40
pazartesi = Matematik, Matematik, Türkçe, Fizik
salı      = Kimya, , Tarih
```

Boş ders saati için iki virgül arası boş bırakılır. Dersten 10 dk önce
açılan tahta o derse sayılır, teneffüste yazılanlar önceki derste kalır.

## Defter oluşturma

**Pencereden:** Uygulama menüsünde *Pardus Kalem Kayıtları*
(`pardus-pen --kayitlar`).

* Solda günler ve dersler, ortada otomatik bulunan defter sayfaları.
* Zaman çubuğuyla dersin herhangi bir anına gidilebilir.
  **Bu anı deftere ekle** ile o an sayfa yapılır, **Sayfayı defterden
  çıkar** ile istenmeyen sayfa çıkarılır.
* Sağda ders adı ve not yazılıp **Kaydet** ile etiketlenir.
* **Bu oturumu PDF olarak kaydet** veya **Ders defteri oluştur**
  (ders + tarih aralığı) ile PDF alınır.

**Komut satırından:**

```sh
# Matematik dersinin aralık ayı defteri
pardus-pen --defter-pdf matematik.pdf --ders Matematik \
           --baslangic 2026-12-01 --bitis 2026-12-31

# tek oturum
pardus-pen --defter-pdf ders.pdf --oturum "$HOME/Belgeler/Pardus Kalem Kayıtları/2026-12-24/08-31-12"

# başka bir klasördeki (ör. USB bellek) kayıtlar
pardus-pen --defter-pdf defter.pdf --kok /media/usb/kayitlar
```

## Ayarlar

`~/.config/pardus-pen.conf` dosyasına eklenebilir (yazılmazsa varsayılanlar
kullanılır):

| Ayar | Varsayılan | Açıklama |
|---|---|---|
| `record` | `true` | Kaydı tamamen açar/kapatır |
| `record-dir` | boş | Kayıt klasörü (boşsa `~/Belgeler/Pardus Kalem Kayıtları`) |
| `record-screen` | `true` | Şeffaf modda ekran görüntüsü |
| `record-idle-minutes` | `25` | Bu kadar dakika boşluktan sonra yeni oturum |
| `record-keep-days` | `0` | Bu günden eski kayıtları sil (0 = silme) |
| `record-min-free-mb` | `1024` | Bu kadar boş alan kalınca kaydı durdur |

Ortam değişkenleri: `PARDUS_PEN_RECORD_DIR` klasörü değiştirir,
`PARDUS_PEN_NO_RECORD=1` kaydı kapatır.

## Kurulum

### Hazır deb paketi

Depo GitHub'a gönderildiğinde `.github/workflows/ders-kaydi.yml` Debian 12
(Pardus 23 / ETAP 23) ve Debian 13 (Pardus 25) için testleri çalıştırır ve
`.deb` paketini *Actions → Artifacts* altına koyar.

```sh
sudo apt install ./pardus-pen_4.4.0+derskaydi1_amd64.deb
# resmi güncelleme bu sürümün üzerine yazmasın:
sudo apt-mark hold pardus-pen
```

### Tahtanın üzerinde derleme

```sh
sudo apt install meson ninja-build pkgconf libarchive-dev qt6-base-dev \
     libqt6svg6-dev libpoppler-qt6-dev libdbus-1-dev devscripts equivs
git clone -b ders-kaydi <bu depo> pardus-pen && cd pardus-pen
sudo mk-build-deps -ir
dpkg-buildpackage -us -uc -b
sudo apt install ../pardus-pen_*.deb
sudo apt-mark hold pardus-pen
```

### Testler

```sh
meson setup build -Dtests=true -Dbackgrounds=$PWD/data/backgrounds
ninja -C build
QT_QPA_PLATFORM=offscreen meson test -C build --print-errorlogs
```

Testler gerçek Pardus Kalem bileşenlerini ekransız 1920x1080 sanal tahtada
fare olaylarıyla kullanır: tahtayı doldurur, yarısını siler, üzerine yazar,
küçük bir düzeltme yapar, geri alır, temizler, kareli kağıtlı yeni sayfaya
geçer. Sonra kaydı okuyup şunları doğrular: son hal piksel piksel aynı,
silinmeden önceki tahta piksel piksel deftere girmiş, tahtaya yazılan hiçbir
piksel kaybolmamış, her darbe ayrı zaman damgalı, PDF ve Kayıtlar penceresi
çalışıyor, SIGTERM ve SIGKILL sonrası kayıt eksiksiz.

## Gizlilik

Kaydedilen yalnızca tahtaya yazılanlardır. Ses, kamera veya kişisel bilgi
kaydedilmez. Yine de öğretmenlerin kaydın varlığından haberdar olması
gerekir. Kaydı kapatmak için `record=false` yazmak yeterlidir.
