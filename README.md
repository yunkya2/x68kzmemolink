# X68000 Z USBメモリ & ネットワークアダプタ「めもりんく君 Z」ドキュメント

## 概要

「めもりんく君Z」 は、[X68000 Z](https://www.zuiki.co.jp/x68000z/) に USB で接続して、microSD カードをUSB メモリとして利用しつつ、Wi-Fi 経由のネットワーク機能を X68000 Z から使えるようにするデバイスです。
[x68kzremotedrv](https://github.com/yunkya2/x68kzremotedrv) の後継です。

![MemoLinkZ](image/memolinkz.png)

BOOTH で発売予定の、[Raspberry Pi Pico 2 W](https://www.raspberrypi.com/documentation/microcontrollers/raspberry-pi-pico.html) と microSD スロットを組み合わせたデバイスでの利用を基本としていますが、一部の機能以外はお手持ちの Pico W / Pico 2 W にファームウェアを書き込んで使うこともできます。
ドキュメント中では、それぞれ「BOOTH版」「Pico 2 W 版」「Pico W 版」と呼びます。

## 対応機種

[X68000 Z](https://www.zuiki.co.jp/x68000z/) シリーズの公式エミュレータで動作します。

- X68000 Z EARLY ACCESS KIT
- X68000 Z PRODUCT EDITION
- X68000 Z2 SUPER/XVI (X EMULATOR のみ対応)

※ X68000 Z2 の Hacker's EMULATOR は現時点では未対応です。後日の対応を予定しています。

## できること

- **microSD のディスクイメージ**: microSD 上のハードディスクイメージを、X68000 Z の SCSI ハードディスクとして使えます (BOOTH 版のみ)。
- **リモートドライブ**: Wi-Fi 上の SMB サーバ(Windows PC や NAS)の共有フォルダを、Human68k のドライブとして使えます(最大 7 台)。共有フォルダ上のシステムからの起動もできます。
- **ネットワーク通信**: X68000 のプログラムから Wi-Fi 経由の TCP / UDP / ICMP 通信を使えます。
- **TLSソケット機能**: ネットワーク通信の際、httpsの暗号化を Pico 側で処理できます (BOOTH版, Pico 2 W版のみ)。
- **MimicX-app 連携**: くにちこ氏の開発された [MimicX-app](https://github.com/kunichiko/MimicX-app) にBLE-MIDIで接続し、入力をキーボード・マウス・ゲームパッドとして X68000 Z へ送れます。

### 機能比較

| | BOOTH 版 | Pico 2 W 版 | Pico W 版 |
| --- | --- | --- | --- |
| 構成 | Pico 2 W + microSD スロット | Pico 2 W | Pico W |
| uf2 書き込み | 不要(書き込み済み) | 必要 | 必要 |
| microSD のディスクイメージ利用 | ○ | ✗ | ✗ |
| SMB リモートドライブ(最大 7 台) | ○ | ○ | ○ |
| ツールドライブ(`zremote.x`、`zinetd.x`) | ○ | ○ | ○ |
| zinetd(TCP / UDP / ICMP) | ○(同時ソケット数は 16) | ○(同時ソケット数は 16) | ○(同時ソケット数は 8) |
| TLS ソケット機能(`SOCK_STREAM_TLS`) | ○ | ○ | ✗ |
| MimicX-app 連携 | ○ | ○ | ○ |
| PC からの設定(`config.txt`) | ○ | ○ | ○ |

※ Pico 2 WにmicroSDカードスロットを接続することで、BOOTH版同様にmicroSDのディスクイメージを利用できるようになります。接続については [リファレンス](Reference.md#参考pico-2-wにmicrosdを接続する場合) を参照してください。

## 使い方

1. [クイックスタートガイド](QUICKSTART.md) に従って接続設定を行います。
2. 各機能の使い方とコマンドの詳細は [リファレンス](Reference.md) を参照してください。

## 注意と制約事項

- [x68kzremotedrv](https://github.com/yunkya2/x68kzremotedrv) にあった、共有フォルダ上の HDS ファイルを直接 SCSI ディスクイメージとしてマウントする機能(リモートイメージ)には対応していません。
  - リモートイメージが必要な場合は x68kzremotedrv を使ってください
  - リモートのHDSファイルを起動ドライブにする必要がない場合は[ループバックドライバ](https://github.com/yunkya2/loopdrv-x68k)も使えますので、こちらの利用も検討してみてください
- リモートドライブの台数、ツールドライブの有効／無効、MimicX の設定の変更は X68000 Z の電源再投入後に反映されます。本体上面の RESET ボタンによるエミュレータの再起動では反映されません。
- ファームウェアと X68000 側のツール(`zremote.x`、`zinetd.x`、ドライバ)は、同じバージョンで使ってください。
- microSDやPicoを接続し直した後は、X68000 Zの電源を再投入してください。
- そのほかの注意は [リファレンス](Reference.md#使うときの注意) にまとめています。

## ライセンス

Copyright (c) 2026 Yuichi Nakamura (@yunkya2)

このリポジトリにある作者が新たに作成したソースコードは MIT ライセンスとします。

`zinetd.x` のソースコードには、(株) 計測技研 が開発したフリーソフトウェアとして
http://retropc.net/x68000/software/internet/kg/tcppackb/
にて無償配布されている「TCP/IPドライバ無償配布パッケージ(B PACK)」に含まれる以下のソースコ
ードを使用しています。
- tcpipdrv.h
- network.h
