# X68000Z専用キーボードモードの設計

状態: 実装済み。
参考: [x68kzkbd-pico](https://github.com/yunkya2/x68kzkbd-pico)（`README.md`、`hid_app.c`。作者の解析による非公式情報）、[USBKBD2X68K の実機キー割り当て](https://github.com/kani7/USBKBD2X68K/blob/master/keymap_zuikey.h)、[MimicX-app](https://github.com/kunichiko/MimicX-app)（`lib/protocol.dart`、`lib/x68k_shared_state.dart`）。

## 1. 目的

X68000Zは、接続されたキーボードのVID/PIDが専用キーボード（VID `0x33dd`、PID `0x0011`）のときに動作を変え、専用キーボードにしかないキーやLED制御を使えるようにする。
Mimic bridgeは既定でJIS日本語キーボードとして振る舞う。flashの設定により、専用キーボードのVID/PIDで動作するモードを選べる。

## 2. モード設定

| 項目 | 内容 |
| --- | --- |
| 設定名 | `USBID`（`0`=デフォルト、`1`=X68000Z） |
| 保存先 | flash設定（[config-flash-design.md](config-flash-design.md)） |
| 反映時期 | USBの列挙時にデスクリプタを決めるため、変更後はPicoの再起動（USB再接続）が必要 |
| 利用条件 | `MIMIC` が有効な場合に変更できる。無効時は標準VID/PIDを使い、保存値は保持する |
| 設定方法 | `config.txt` の `USBID: 1`、設定GUIの詳細設定にある `USBID`、または `zremote config -u 1` |

## 3. USBデバイス構成

X68000Zモードでは、デバイスデスクリプタのVID/PIDを `0x33dd:0x0011` に切り替える（`tud_descriptor_device_cb()` で返す値を、`tusb_init()` より前に読んだ設定で決める）。デフォルトモードは `include/vd_usb.h` の `0xcafe:0x4025`。

Mimic bridgeとゲームパッドが有効の場合、両モードで次のUSB構成を共用する。[Mimic設定](mimic-bridge-config-design.md)に応じてHIDを省く。

| インターフェース | 内容 |
| --- | --- |
| IF0 | MSC |
| IF1 | ZUSBベンダ |
| IF2 | Boot Keyboard（EP `0x81`） |
| IF3 | 拡張HID（FeatureレポートID 10、EP `0x82`） |
| IF4 | マウス |
| IF5 | ゲームパッド |

IF2のHIDレポート記述子はJISモードと共通のTinyUSB標準Boot Keyboard記述子を使う。IF3はLED制御用のFeatureレポートID 10のみを定義する。HIDのGlobal Push/Popで埋めて、記述子の全長を[zkeyboard.txt](zkeyboard.txt)の実機キャプチャと同じ125バイトにする。キー入力はIF2で送信する。X68000ZモードではIF3のID 10のSET_REPORTを処理する。

## 4. LED制御

X68000Zが拡張HIDに対し、Feature レポート ID 10（65バイト）をSET_REPORTで送る。

| 位置 | 内容 |
| --- | --- |
| `data[0]` | `0x0a`（レポートID） |
| `data[1]` | `0xf8` |
| `data[7]` | かな |
| `data[8]` | ローマ字 |
| `data[9]` | コード入力 |
| `data[10]` | CAPS |
| `data[11]` | INS |
| `data[12]` | 未使用 |
| `data[13]` | ひらがな |
| `data[14]` | 全角 |

各LEDの値は明るさ（`0x00`〜`0xff`）。MemoLinkは `tud_hid_set_report_cb()` でこのレポートを受け取り、0以外を点灯としてMimicのLED状態に変換する。

変換先は、すでに実装済みのJISモード用LED転送と同じ `TARGET_RX` の1バイト（bit7=1、0が点灯・1が消灯）。
bit0〜6がかな、ローマ字、コード入力、CAPS、INS、ひらがな、全角に対応する。
JISモードは、USB HIDの標準LED出力レポートのうちCAPSとかなだけを変換する。X68000Zモードでは7種類すべてを変換できる。

## 5. キー

通常モードのキー割り当てはUSBKBD2X68Kに記録された実機のUsageと一致する。専用モードでは、XF1、XF5、ひらがな、全角をBoot Keyboardレポートの修飾キービットで送る。かなはPrint ScreenのUsageで送る。

## 6. ZUSBへの影響

VID/PIDとインターフェース番号が変わると、X68kドライバ（`transport/zusbcomm.c`）の接続条件も変わる。

- ZUSBベンダIFはIF1に置き、ドライバがVID/PIDの複数候補（`0xcafe:0x4025`、`0x33dd:0x0011`）を順に探す。
- 設定番号1の中からクラス `0xff` のインターフェースを探す。`zusb_connect_device()` の第2引数は設定番号。
- 接続後に `CMD_GETINFO` の識別子・プロトコル版・サービス一覧を照合してMemoLink本体を確認する。キーボードとして接続された実機（同じVID/PID）と取り違えないために、この確認が必要。
- 候補すべてに失敗した場合は、SCSI輸送層へ切り替える。

## 7. 注意事項

- `0x33dd` は瑞起のVIDである。製品としての配布や他のホストでの混同を避けるため、専用モードは明示的に選んだ場合のみ使う（既定は `0`）。
- ホストOSはVID/PIDごとにインターフェース構成をキャッシュする。構成を変えるときは、同一のVID/PIDで構成が変わらないかを確認する。
