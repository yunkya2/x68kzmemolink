# zinetd

ZREMOTE のネットワークサービス (サービス ID 2) を使い、PicoのlwIP を計測技研 inetd.x 互換 API
(trap) として X68k に提供する常駐プログラム。設計は [ネットワークサービス](network-service-design.md) を参照。

```
zinetd [-t <trap番号>] [-i <ifname>]
zinetd -r        # 常駐解除
```

## 由来

[winetd](https://github.com/yunkya2/pilederx_wifipcm) (yunkya2, MIT) を元に、W5500 疑似レジスタ層を
ZREMOTE のソケットレベル要求 (`include/vd_net.h`) に置き換えたもの。`network.h` / `tcpipdrv.h` は
計測技研 (Copyright (C) 1994 First Class Technology) のヘッダを元にしている。

## 利用条件

MemoLinkZ の service 2 が必要。常駐 ZREMOTE がなければ、ZUSB、SCSI（ID6、なければID0）の順に直接接続する。直接接続で常駐すると zremote も同じ通信口を利用できる。ファームウェアと X68k 側ツールは一緒に更新する。Wi-Fi未接続の場合はエラー終了する。常駐時はインターフェース名、MACアドレス、IPアドレス、ネットマスク、ゲートウェイ、DNSと、設定済みならドメイン名を表示する。
通信にはWi-Fi接続が必要だが、SMB共有の設定は必須ではない。
起動オプションのtrap番号は0～7、-1は不使用、-2は自動選択（既定）。インターフェース名は既定でen0。
API呼び出し前にスーパーバイザモードへ移行する。

IPv4のTCP/UDP/ICMPに対応する。TLSクライアントはPico 2 Wで利用でき、Pico WではTLSソケット作成がエラーになる。ネットワーク設定変更は未対応。
TLSは socket() の種別に SOCK_STREAM_TLS（SOCK_STREAM + 8）を指定するとPico側で処理する。
TLSソケットへの送受信は平文を扱う。zinetdからのSNI指定とTLSサーバは未対応。
ソケット数・データ上限・DNSと接続待ちの動作は [ネットワーク設計](network-service-design.md) を参照。
単体ビルドは [ビルド手順](build-and-flash.md#x68kツールとサンプル)、
実機確認済みの操作は [検証済み項目](verified.md#ネットワーク) を参照。

常駐解除では常駐側のソケットを解放し、失敗時は解除を中止する。
数値IP指定のpingでも逆引きを伴う場合があり、`ping -n <IP>` で名前解決を省略できる。
