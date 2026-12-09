# 識別文字列一覧

バイナリに埋め込まれ、機器・ドライバ・ファイルの識別に使う文字列と値の一覧。
他のソフトウェアや機器が名前で探す文字列は、変更すると互換性に影響する。

## Pico W / Pico 2 W ファームウェア

| 種別 | 文字列・値 | 場所 |
| --- | --- | --- |
| USB VID/PID | `0xcafe` / `0x4025` | `include/vd_usb.h` |
| USB VID/PID（X68000 Z専用キーボードモード） | `0x33dd` / `0x0011` | `include/vd_usb.h` |
| USB メーカー名 | `X68000Z` | `src/usb_descriptors.c` |
| USB 製品名 | `X68kZMemoLink Virtual Storage` | `src/usb_descriptors.c` |
| USB シリアル番号 | Pico 固有 ID | `src/usb_descriptors.c` |
| USB インターフェース名 | `MSC interface`、`ZUSB interface`、`HID Keyboard interface`、`HID ZKBD interface`、`HID Mouse interface`、`HID Gamepad interface` | `src/usb_descriptors.c` |
| MSC INQUIRY | ベンダー `X68000Z `、製品 `X68kZMemoLink   `、リビジョン `0.1 ` | `src/usb_msc.c` |
| FAT ボリュームラベル | `MEMOLINK   FAT32` | `src/volume.c` |
| ルートのボリュームラベル項目 | `X68KZREMOTE` | `src/volume.c` |
| 仮想ファイル | `SCSI.INI`、`SCSIRMT.HDS` | `src/volume.c` |
| ツールドライブのラベル・検索名 | `MemoLinkZTools`、`MEMOLINKZTOOLS` | `src/tools_drive.c` |
| リモートディスクのセクタ0 | オフセット0に `X68SCSI1`（SCSI HDDシグネチャ）、オフセット16に `X68kZMemoLink001` | `src/remote_disk.c` |
| リモートディスクのパーティション表 | `X68K`、各エントリ `Human68k` | `src/remote_disk.c` |
| BLE ローカル名・GAP デバイス名 | 既定値 `MemoLinkZ`（`MIMICNAME` で変更可） | `src/mimic_bridge.c` |
| BLE サービス UUID | 128bit（広告データに格納） | `src/mimic_bridge.c` |

Picoの起動ログには機種名とビルド時の git describe を表示する。GETINFOの verstr もビルド識別子を返し、15バイトを超える場合は短縮コミットIDを使う。通信プロトコル版はGETINFOの別フィールドで返す。

## X68000 側

| 種別 | 文字列・値 | 場所 |
| --- | --- | --- |
| ドライバのデバイスヘッダ名 | `\x01SCHDISK`（SCSI BOOTROM がこの名前のドライバだけを認識する） | `driver/head.S` |
| 設定用デバイス名（`CONFIG_DEVNAME`） | `\x01ZREMOTE` | `include/config.h` |
| zinetd のデバイスヘッダ名 | `/zinet//` | `tools/zinetd/head.S` |
| zinetd の常駐判定・解除対象 | `/zinet//` | `tools/zinetd/zinetd.c`、`transport/transport.c` |
| TCP/IP スタックの検出 | メモリ管理ブロックの `TCP/IP` | `tools/zinetd/zinetd.c` |
| ドライバの起動表示 | `X68000 Z Remote Drive Driver (version <git describe>) ID=` | `driver/scsiremote.c` |
| zinetd の起動表示 | `X68000 Z Remote Drive Network driver version <git describe>` | `tools/zinetd/zinetd.c` |
| zremote の表示 | `X68000 Z Remote Drive Service version <git describe>` | `tools/zremotecli.c` |
| 設定 GUI のタイトル | `Remote Drive Service for X68000 Z  Version <git describe>` | `tools/settingui.c` |
| プログラム名 | `zremote` | `tools/zremotecli.c` |

X68000 側のバージョン文字列はビルド時の `git describe --tags --always` から作る。
