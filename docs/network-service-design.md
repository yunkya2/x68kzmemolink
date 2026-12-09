# ネットワークサービス（service 2）の設計

状態: Pico側（`src/net_service.c`、`src/net_worker.c`、`src/net_tls.c`、`include/vd_net.h`）と、TLSクライアントに対応した `zinetd.x` を実装済み。
Pico 2 W / Pico Wをビルド対象とする。ホストテストの範囲は7節、実機確認済みの操作は [検証済み項目](verified.md#ネットワーク) を参照。
参考: [pilederx_wifipcm](https://github.com/yunkya2/pilederx_wifipcm)（`winetd.x`、疑似 W5500）、[joynetd](https://github.com/yunkya2/joynetd) `winetd/main`（MIT）。

## 1. 目的と範囲

PicoのWi-Fi + lwIP を X68k から直接使えるようにする。
X68k 側には常駐コマンド `zinetd.x` を用意し、計測技研 inetd.x 互換 API（trap 経由、`_TI_*`）を提供して、既存のネットワークアプリを動かせるようにする。

- 通信路は service 2。SCSI 通信路・ZUSB のどちらでも同じ要求を使う（`com_service`）。
- IP設定はWi-Fi接続時にDHCPで得たものをSMBと共用する。SMBサーバやマウント先が未設定でも利用できる。設定機能（ifconfig 相当）は持たず、現在値の取得のみ。
- 範囲: TCP / UDP ソケット、名前解決、インターフェース・経路の参照。
- TLSはクライアントのみ。`NET_SOCKET` の type に `VDNET_SOCK_TLS` を設け、Pico側でmbedTLSを使って暗号化する（[5.5](#55-tls)）。サーバ（listen / accept）は対象外。
- raw ソケット: ICMP のみ（`ping` 用）。詳細は 5.6。
- 範囲外: ICMP 以外の raw プロトコル、TLS サーバ・クライアント証明書、ARP / 経路の編集、RIP、ifconfig による設定。

## 2. 参考実装との違い

参考実装は X68k と Pico 2 W の間を疑似 W5500 のレジスタアクセス（メモリマップドバス）でつなぎ、`winetd.x` が W5500 を操作する。
この方式を本プロジェクトの通信路に載せると、1 回のソケット操作に数百回のレジスタアクセスが必要になり、1 回ごとに通信路 1 往復（SCSI / ZUSB）がかかるため遅すぎる。

そこで **ソケット単位のオフロード** にする。

| | pilederx_wifipcm | 本設計 |
| --- | --- | --- |
| X68k-Pico 間 | 疑似 W5500 レジスタ | ソケット操作の要求・応答 |
| TCP/IP スタック | W5500 互換層 + lwIP | lwIP BSD socket を直接使用 |
| X68k 側 API 層 | `inetcmd.c`（レジスタ操作） | `zinetd.x`（要求の発行） |
| 1 操作あたりの往復 | 多数 | 原則 1 回 |

```mermaid
flowchart TB
  APP[ネットワークアプリ] -->|"trap #n / _TI_*"| ZI[zinetd.x 常駐]
  ZI -->|"com_service(2, ...)"| DRV[ZREMOTE ドライバ]
  DRV -->|SCSI通信路 / ZUSB| SVC[Pico: service 2 ハンドラ]
  SVC --> LWIP[lwIP BSD socket]
  LWIP --> CYW[cyw43 Wi-Fi]
```

## 3. 制約

- Pico側の要求・応答バッファは各15,872バイト（32ページ×496）。X68kドライバの上限はCONFIG_DATASIZE（15 KiB）。ソケットのデータは1要求最大4096バイト。TCPの分割・UDPのIPフラグメントはlwIPに任せる。
- USBの要求は同期処理だが、service 2は専用の `net-service` タスクへ依頼する。SMB再接続ジョブと待ち行列を共有しない。pollの待ちは最大5 msで、未完了はEAGAINを返す。
- close・shutdownは別の `net-close` タスクで実行する。lwIP内部のFIN待ちをUSB応答から切り離す。
- ZUSBの応答待ちは30秒、SCSI側にはタイムアウトがない。
- ソケットテーブルはPico 2 Wが16枠、Pico Wが8枠。受信バッファを各ソケットに追加せず、共通の応答バッファへコピーする。実際に同時利用できる数は接続状態とメモリ使用量にも依存する。
- `PICO_HEAP_SIZE=0x17800` はリンカの最小予約量であり、実行時ヒープの上限ではない。lwIP専用の `MEM_SIZE` と、FreeRTOS・SMBが使うnewlibヒープは別に扱う。

| リソース | Pico 2 W | Pico W |
| --- | --- | --- |
| service 2のソケット枠 | 16 | 8 |
| TCP PCB / listen PCB | 24 / 16 | lwIP既定の5 / 8 |
| UDP PCB / RAW PCB | 20 / 16 | lwIP既定の4 / 4 |
| netconn | 32 | lwIP既定の16 |
| lwIPヒープ MEM_SIZE | 64 KiB | 4000バイト |
| PBUFプール / TCPセグメント | 48 / 128 | 24 / 32 |
| データ上限 / poll待ち上限 | 4096バイト / 5 ms | 4096バイト / 5 ms |

Pico 2 WのTCP PCBは、service 2の16枠にSMB最大7接続と余裕1枠を加えた24枠。
UDP/netconnにもDHCP・DNS等の余裕を持たせる。winetdの通常8番号＋accept用8番号に対し、
本実装は同じ16番号をTCP/UDP/RAWで共用し、待受とaccept済み接続もそれぞれ1枠と数える。
高負荷時にはバッファやセグメント不足による部分送信・EAGAIN・ENOMEMが発生し得る。

## 4. プロトコル

上限値は3節の資源表を参照。
NET_INFOの `socket_limit` で機種別の枠数を返す。
error/status等の完全な定義は `include/vd_net.h` を正とする。

service 2 の要求は先頭 1 バイトがコマンド番号、応答は先頭 1 バイトが `int8_t status`。構造体は 16 ビット境界に揃える（service 0 と同じ）。定義は `include/vd_net.h` に置く。

### 4.1 status とエラー

`status` は0で成功、負でエラー。X68k 側（`zinetd.x`）が errno に変換する。

| status | 意味 | errno |
| --- | --- | --- |
| 0 | 成功 | - |
| `VDNET_EAGAIN` | まだ完了しない（再要求する） | EAGAIN / EINPROGRESS |
| `VDNET_ECLOSED` | 相手が切断した | 受信は0（EOF）、他はEPIPE |
| `VDNET_ECONNREFUSED` | 接続拒否 | ECONNREFUSED |
| `VDNET_ETIMEDOUT` | タイムアウト | ETIMEDOUT |
| `VDNET_EBADF` | ソケット番号不正 | EBADF |
| `VDNET_ENOMEM` | ソケット / メモリ不足 | ENOMEM |
| `VDNET_EINVAL` | 引数不正 | EINVAL |
| `VDNET_ENETDOWN` | Wi-Fi 未接続 | ENETDOWN |

lwIPの `errno` からPico側で変換する。エラー番号と格納APIはnewlib・libsmb2と統一し、
`lwipopts.h` で `LWIP_PROVIDE_ERRNO` を無効化して `LWIP_ERRNO_STDINCLUDE` を指定する。
対象ツールチェーンのコンパイル設定を使い、lwIP・service 2・libsmb2の定義が一致することをテストする。

### 4.2 コマンド

ソケットは Pico 側のテーブル番号（`sock`、0〜N-1）で指す。lwIP の fd は X68k に見せない。lwIP ソケットは常に non-blocking で使う。

| 番号 | コマンド | 内容 |
| --- | --- | --- |
| 0x01 | `NET_INFO` | IP / マスク / ゲートウェイ / DNS / MAC / ホスト名 / リンク状態 / RSSI を返す（読み取りのみ） |
| 0x02 | `NET_RESET` | zinetdの常駐時に既存ソケットとDNS状態の解放を予約する |
| 0x10 | `NET_SOCKET` | type（STREAM / DGRAM / RAW / TLS）とプロトコルを指定して作成、`sock` を返す |
| 0x11 | `NET_BIND` | ローカルアドレス・ポートを指定 |
| 0x12 | `NET_LISTEN` | backlog を指定 |
| 0x13 | `NET_ACCEPT` | 接続済みなら新しい `sock` と相手アドレスを返す。なければ `EAGAIN` |
| 0x14 | `NET_CONNECT` | 接続開始。再要求またはSOCKSTATEで完了を確認（`EAGAIN` → 成功 / エラー） |
| 0x15 | `NET_CLOSE` | 非同期のcloseを予約して論理的に閉じる（TCPはgraceful） |
| 0x16 | `NET_SHUTDOWN` | `how` を指定 |
| 0x20 | `NET_SEND` | TCP 送信。受理したバイト数を返す（部分送信あり） |
| 0x21 | `NET_RECV` | TCP 受信。最大 `maxlen`、なければ `EAGAIN`、EOF は `ECLOSED` |
| 0x22 | `NET_SENDTO` | UDP 送信（宛先付き） |
| 0x23 | `NET_RECVFROM` | UDP 受信（送信元付き） |
| 0x30 | `NET_GETSOCKNAME` | ローカルアドレス |
| 0x31 | `NET_GETPEERNAME` | 相手アドレス |
| 0x32 | `NET_SOCKOPT` | REUSEADDR、KEEPALIVE、NODELAY、BROADCAST、ERROR（取得のみ） |
| 0x33 | `NET_SOCKSTATE` | 状態（未使用・未接続 / listen / 接続中 / 接続済み）、準備イベントと受信可能バイト数 |
| 0x34 | `NET_TLSHOST` | TLSソケットがSNIに使うサーバ名を指定（CONNECT前のみ） |
| 0x40 | `NET_POLL` | 複数ソケットの読み・書き・例外の準備状態を 1 回で返す。`wait_ms` 付き |
| 0x50 | `NET_RESOLVE` | 名前解決（lwIP DNS）。未完了なら `EAGAIN`、再要求で結果取得 |

`NET_POLL` は X68k 側のビジーポーリングによる往復を減らすためのもの。`wait_ms` は Pico 側で待つ時間の希望値で、`VDNET_WAIT_MS_MAX`（5 ms）を上限とする（それ以上の待ちは X68k 側の再要求で行う）。

### 4.3 アドレス表現

IPv4 のみ。アドレスは 4 バイト、ポートは 16 ビットのビッグエンディアン（X68k 側のネットワークバイトオーダーと一致）。

## 5. Pico側の設計

### 5.1 ファイル構成

- `src/net_service.c` / `.h`: service 2 のハンドラ、ソケットテーブル。`ml_service_register(VD_SERVICE_NET, ml_net_service)` で登録し、`ml_service_bitmap()` に反映する。
- `src/net_worker.c`: ソケット要求と非同期切断制御のタスク・キュー。
- `include/vd_net.h`: 要求・応答の構造体とコマンド・status。service番号は `include/vd_scsi.h` に定義。

### 5.2 ソケットテーブル

固定長配列でfd、type、state等を管理する。ソケットごとの専用データバッファは持たない。
未接続の `NET_ACCEPT` 用listenソケットはlwIPのbacklogに任せる。
非ブロッキングconnectの完了は `NET_CONNECT` の再要求または `NET_SOCKSTATE` で確認し、
SO_ERRORの結果から状態を更新する。接続失敗はテーブルに保持し、SO_ERRORを読み出した後もエラーを返せるようにする。

### 5.3 タスク構成と lwIP 呼び出し

```mermaid
sequenceDiagram
  participant X as X68k
  participant U as usb_sd
  participant S as sd
  participant N as net-service
  participant C as net-close
  X->>U: service 2要求
  U->>S: リモート要求をキューへ投入
  S->>N: 空きワーカーを確保して通知
  N->>N: lwIPの非ブロッキング操作
  opt close / shutdown
    N->>C: fdと制御操作をキューへコピー
  end
  N-->>S: 結果 / EAGAIN
  S-->>U: 完了通知
  U-->>X: 応答
  C->>C: 時間のかかる切断処理
```

- `network` はWiFi・SMBの接続と設定ジョブ、`net-service` はservice 2のソケット表を所有する。接続処理の状態確認と要求投入の競合を作らず、空きワーカーをセマフォで確保してからUSBバッファを貸す。
- ワーカーが使用中ならバッファを渡さずEAGAINを返す。INFOの場合も常に応答構造体全体を返す。
- `net-service` が要求を書き終えて完了通知した後、USBが応答を返す。完了後にワーカーがUSBバッファへ書くことはない。
- pollの待ちは最大5 ms。ただしRTOSのスケジューリングやSDKのロックを含む要求全体の時間を5 msに保証するものではない。
- CLOSEは論理的にソケットを閉じ、fdの解放を `net-close` へ渡して成功を返す。実際の解放まではlwIPの資源を消費する。キュー投入できない場合は非公開の退役状態に保持し、保守処理で再試行する。
- SHUTDOWNは処理中にEAGAINを返し、同じ要求の再送で結果を取得する。処理中のソケットへ他の操作は行わない。CLOSEを受けた場合も、shutdown完了までスロットを保持する。
- shutdownの完了結果と全解放要求はC11 atomicで共有する。完了前にソケット表の要素を再利用しない。
- 制御キューは `MEMP_NUM_NETCONN` 件で、未完了の制御操作はfdあたり1件。close/shutdownの処理中も他のソケットや情報取得を継続できる。
- WiFiの初期化完了を公開してからSDKへ入る。未初期化のINFOはSDKを呼ばず、接続情報をゼロにしてENETDOWNを返す。
- `net-service` のスタックは3072ワード（12 KiB）、`net-close` は512ワード（2 KiB）。WiFi/SMB用の `network` は2048ワード（8 KiB）。

### 5.3.1 名前解決

`dns_gethostbyname` を `cyw43_arch_lwip_begin/end` の間で呼ぶ。キャッシュ済みなら即応答、未解決なら `EAGAIN` を返し、結果は小さな 1 エントリのキャッシュに保持して再要求で返す。

zinetdの `res_query` / `res_send` は、DNS用のUDPソケットで問い合わせる。
問い合わせ先が未取得なら、最初の送信前にPicoのインターフェース情報からDNSサーバを取得する。
DNSサーバがない場合や受信状態の取得が失敗した場合は、タイムアウトを待たず失敗を返す。

数値IP指定のpingも応答元の逆引きを行う場合がある。表示RTTが短いのに表示を待つ場合は、
`ping -n <IP>` で名前解決を省いた動作と比較する。実際の表示RTTと逆引き時間は別に扱う。

### 5.4 ネットワークタスクの動作

- SSID が設定されていれば Wi-Fi 接続と DHCP を行う。SMB サーバーが未設定でも service 2 を利用できる。SMB サーバーが設定されていれば、設定された共有へ接続する。共有からサーバー時刻を取得できていない場合は `IPC$` に接続し、X68000 へ返す時刻を取得する。
- 状態（`VD_NET_*`、`ml_remote_state()`）には「Wi-Fi 接続済み、SMB なし」があり、`CMD_GETSTATUS` で取得できる。
- Wi-Fiが切れている間、通常ソケット要求はENETDOWNになる。SMB共有準備後のリンク確認で切断を検出したとき、またはWi-Fi設定を即時反映したときにml_net_resetで全ソケットとDNS状態の解放を予約し、専用タスクの保守処理で退役・非同期解放する。zinetd の常駐時にも service 2 の `VDNET_CMD_RESET` で解放を予約する。
- SMB未設定のWi-Fi単独運用では、未準備経路のconnect_rootsでリンクの確認・再接続を行い、共有準備後のソケット解放分岐は通らない。
- DHCP 取得済みアドレスは SMB と共通。`NET_INFO` は `netif_default` から読む。

### 5.5 TLS

`zinetd.x` は `SOCK_STREAM_TLS`（`SOCK_STREAM + 8`）を `VDNET_SOCK_TLS` に変換する。接続・送受信は既存のストリームAPIを使う。zinetdからのSNI指定は未対応。

Pico 2 WでのみTLSクライアントを利用できる。Pico WではTLSソケット作成がEINVALになる。`src/net_tls.c` がlwIPのノンブロッキングfd上でmbedTLS 3.6（TLS 1.2）を直接使う。設定は `src/memolink_mbedtls_config.h`。

- `NET_SOCKET` の type=`VDNET_SOCK_TLS` はTCPソケットを作る。`NET_TLSHOST` でSNI用のサーバ名を指定できる（省略可）。
- `NET_CONNECT` はTCP接続の完了後にハンドシェイクを進め、完了までEAGAINを返す。再要求または `NET_SOCKSTATE` で進行を確認する。完了すると接続済みになる。失敗は `VDNET_ETLS`（メモリ不足はENOMEM）で、セッションは解放される。
- セッションはCONNECT開始時に確保する。同時に使えるTLSソケットはPico 2 Wで2（`NET_TLS_LIMIT`）。超えるとCONNECTがENOMEMになる。
- `NET_SEND` / `NET_RECV` は平文を扱う。RECVのEOFは `ECLOSED`（close_notifyまたはTCP切断）。mbedTLSが復号済みで保持するデータは、`NET_SOCKSTATE` の `readable` / POLLIN と `NET_POLL` のPOLLINに反映する（`readable` は復号済みバイト数のみ）。
- 送信ではmbedTLSがレコードバッファに受理した時点で送信済みとして返し、未送信分は次の要求の先頭で送り出す。
- `NET_CLOSE` はclose_notifyを一度だけ試みてからTCPを閉じる。`NET_SHUTDOWN` はTCPのshutdownのみで、close_notifyは送らない。
- `NET_SENDTO` / `NET_RECVFROM` / `NET_LISTEN` / `NET_ACCEPT` は `EINVAL`。
- サーバ証明書は検証しない（暗号化のみ。なりすましは防げない）。
- mbedTLS設定ではRSA鍵交換、ECDHE-ECDSA、ECDHE-RSAと、AES-CBC / AES-GCMを有効にする。RSA署名はPKCS#1 v1.5とRSA-PSSに対応する。TLS 1.2のみ対応し、TLS 1.0 / 1.1 / 1.3は非対応。
- 受信レコードバッファは16 KiB、送信は2 KiB。service 2の送信要求は最大4 KiBで、TLSでは部分送信の戻り値に従って残りを再送する。

### 5.6 raw ソケット（ICMP）

- `ping` など ICMP を使うアプリのため、`NET_SOCKET` の type=RAW、protocol=ICMP のみ許可する。それ以外のプロトコルは `EINVAL`。lwIP は `LWIP_RAW` 有効、`SOCK_RAW` + `IPPROTO_ICMP` を使う。
- 送受信は `NET_SENDTO` / `NET_RECVFROM` を共用する。送信データは ICMP ヘッダ以降、受信データは lwIP の仕様により IP ヘッダ付き。W5500 の IPRAW と同様に、`zinetd.x` が IP ヘッダを除いてアプリへ返す。
- ICMP チェックサムは lwIP が自動計算しないため、X68k 側（アプリ）が付ける。
- RAW PCB 数（`MEMP_NUM_RAW_PCB`、Pico 2 Wは16、Pico Wは4）は lwIP 内部の ping 等と共有。RAW専用の個数制限は設けず、機種別の共通枠とlwIP側のPCB上限に従う。

### 5.7 リソースの後始末

- zinetd の常駐時に `VDNET_CMD_RESET` で全ソケットの解放を予約し、専用タスクの保守処理で退役させ、fdを非同期で閉じる。service 0 の `CMD_GETINFO` は情報照会のみ行う。
- `zinetd -r` は常駐データに保存された関数ポインタで、常駐側のソケットを閉じる。成功後にベクタとデバイスチェーンを復元し、常駐メモリを解放する。解放に失敗した場合は常駐解除を中止する。異なる常駐データ形式の版は拒否する。

## 6. X68k 側の設計

### 6.1 zinetd.x

- `tools/zinetd/` に置く。常駐ZREMOTEの通信口を優先し、見つからない場合は共通通信部でZUSBまたはSCSIに直接接続する。GETINFOでservice 2の登録を確認する。直接接続で常駐すると、zremoteから設定用のservice 0を呼べる。
- 起動オプション: `-t`（trap番号、既定は空き番号）、`-i`（インターフェース名、既定en0）、`-s`（SCSI直接接続時のID、0〜6）、`-r`（常駐解除）。設定ファイルは当面なし。
- inetd.x 互換 API の `_TI_*` を trap 経由で受け、下表のとおり要求に変換する。

| `_TI_*` / API | 要求 |
| --- | --- |
| socket / bind / listen / accept / connect | `NET_SOCKET` / `NET_BIND` / `NET_LISTEN` / `NET_ACCEPT` / `NET_CONNECT` |
| read_s / recv / write_s / send | `NET_RECV` / `NET_SEND`（ブロッキングは `EAGAIN` の間ポーリング） |
| recvfrom / sendto | `NET_RECVFROM` / `NET_SENDTO` |
| close_s / shutdown | `NET_CLOSE` / `NET_SHUTDOWN` |
| getsockname / getpeername / sockstate / socklen | `NET_GETSOCKNAME` / `NET_GETPEERNAME` / `NET_SOCKSTATE` |
| gethostbyname / gethostbyaddr | X68k側のhostsテーブルを検索 |
| res_query / res_send等 | `inetdns.c` のDNS用UDP（`NET_SENDTO` / `NET_RECVFROM`） |
| iface / route / 自アドレス取得 | `NET_INFO` から合成（読み取りのみ） |
| usesock / recvline / sendline / rrecvchar / recvchar / usflush / seteol / sockmode / setflush / psocket / sockerr | X68k 側のみで処理（`usock` 管理・行バッファ） |

ブロッキング操作はEAGAINの間、同じ要求を繰り返す。受信・acceptの要求には `wait_ms` を指定する。
zinetdは `NET_POLL` を発行しない。非ブロッキングconnectはEINPROGRESSを返し、
アプリはsockstateで接続完了を確認できる。
ノンブロッキングモードは元のinetd.xと同じ方式で、`_TI_sock_top` が返す `usock_array`（先頭 `SOCKBASE`＝128、`DEFNSOCK`＝32個、構造体の配置はinetd.x互換）の `noblock` メンバをアプリが直接書き換える。`noblock` が立っているソケットでは、accept・connect・受信・送信が `EAGAIN` / `EINPROGRESS` で即座に戻る。accept済みソケットの `noblock` は0で作られる。待機中はキー状態を確認し、Ctrl-C / BREAKを受け付ける。

`com_service` と `zi_call` の戻り値は成功時0、通信失敗時は負値。受信バイト数ではない。サービス自体の成否は応答先頭のstatusで判定する。zinetdはNET_INFOでWi-Fi接続を確認してから常駐する。未接続または状態取得に失敗した場合はエラー終了する。

### 6.2 由来

常駐処理・互換API・hosts/services・DNS処理はwinetdを基にし、W5500レジスタ操作をservice 2のソケット要求へ置き換えている。
取り込み元とライセンスは [zinetd](zinetd.md#由来) を参照。

### 6.3 com_service の再入

共通通信部は要求単位で排他し、処理中に重なった要求には通信エラーを返す。直接接続版zinetdは自身のTCP/IP要求とzremoteからの設定要求にも共通の排他を使う。

## 7. 検証

実行手順は [ビルド・テスト](build-and-flash.md#ホストテスト) を参照。

`tests/run_network.sh` は、実際のservice 2処理をPOSIXソケットとpthreadベースのRTOSスタブで実行する。
未初期化INFO、機種別8/16枠、TCP 4096バイトの往復、UDP 1472バイトの往復と4096バイト送信要求の受理、
上限超過の拒否、connectの再要求なしでの状態更新、接続拒否、
切断処理を停止したままの他要求、shutdown再試行、要求受付の排他を確認する。
X68k側は常駐インスタンスの後始末、失敗時の解除中止、DNS出力境界と奇数アドレス、
16枠の管理、部分送信・shutdownの再要求をテストする。

`tests/check_lwip_errno.py` は実際のArmコンパイル設定を使い、lwIP・service 2・libsmb2のerrno定義と格納APIを照合する。
これらはlwIP/CYW43の実無線通信を置き換えるものではない。実機で確認済みの操作は [検証済み項目](verified.md#ネットワーク) を参照。
