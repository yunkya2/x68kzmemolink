# 接続設定

Wi-Fi・SMB・リモートドライブの接続設定は Picoのフラッシュに保存する。
保存済み設定がない場合、ワークグループは `WORKGROUP`、タイムゾーン `TZ` は `JST-9`、時刻補正 `TADJUST` は `0`、自動同期 `TIMESYNC`、`MIMIC`、`MIMICPAD` は `0`、他の接続項目は空欄で起動する。
SSID・サーバ・リモートドライブが未設定のため、ネットワーク接続は開始しない。
`config.txt` にはこのデフォルト値を表示する。保存済みの空欄はデフォルト値で置き換えない。
`.localsetting` や設定ヘッダからビルド時に接続情報を埋め込む機能は使用しない。

PCに接続した単体動作時に、USB仮想FATのルート直下のconfig.txtを編集して設定を変更する。
X68000Zに接続している間はservice 0の設定コマンドを使う。
書込みが2秒間止まると内容を検証し、設定に変更があればフラッシュに保存して再起動する。

仮想側の配置・編集容量上限・ディレクトリ更新の扱いは [仮想FAT](virtual-fat.md) を参照。

## テキスト書式

[config.tmpl.txt](../config.tmpl.txt) は設定未保存時に生成する内容のサンプル。プログラムへ埋め込む入力ではなく、実際の出力は `config_store.c` の `ml_config_to_text` が生成する。
参照元 x68kzremotedrv のテンプレートに合わせ、見出し・`#` コメント・
`項目名: 値` を使用する。出力の改行は CRLF、説明は ASCII とする。
入力は LF も受け付け、項目名は大文字・小文字を区別しない。
値の前後の空白は取り除き、行末コメントや引用符の展開はしない。

| 項目 | 内容 |
| --- | --- |
| WIFI_SSID / WIFI_PASSWORD | Wi-Fi の SSID とパスワード |
| SMB2_SERVER | SMB サーバ名または IP アドレス |
| SMB2_USERNAME / SMB2_PASSWORD | SMB 認証情報 |
| SMB2_WORKGROUP | SMB ワークグループ |
| TZ | POSIX タイムゾーン。既定値 JST-9（UTC+9時間） |
| TADJUST | タイムゾーンとは別に加える補正秒数。既定値0 |
| TIMESYNC | X68000 の起動時にサーバ時刻へ自動同期するか。1=行う、0=行わない（既定値） |
| MIMIC | Mimic-XへのBLE接続とUSB HID。0=無効、1=有効。未設定・空欄は無効。次回起動時に反映 |
| MIMICPAD | Mimic-XのUSBゲームパッド。0=無効、1=有効。未設定・空欄は無効。`MIMIC=0` の場合は無効。次回起動時に反映 |
| USBID | `MIMIC` が有効な場合の USB VID/PID の選択。無効時は標準 VID/PID を使う。`0`=デフォルト、`1`=X68000Z。設定GUIの詳細設定にある `USBID` や `zremote config -u 0\|1` でも変更できる。次回起動時に反映 |
| MIMICNAME | Mimic-XのBLEで見える機器名（GAP Device Nameとスキャンレスポンス）。ASCII表示文字で最大29文字。未設定・空欄は `MemoLinkZ`。設定GUIの詳細設定（`MIMIC` 有効時のみ表示）や `zremote config -n 名前` でも変更できる。次回起動時に反映 |
| TOOLSDRIVE | ツールドライブの有効無効。0=無効、1=有効。未設定・空欄は有効。次回起動時に反映 |
| REMOTEUNIT | SMB用の設定台数0〜7。空欄は0台（リモートドライブなし） |
| REMOTE0 ～ REMOTE6 | 共有名/共有内フォルダ。空欄は未マウント。台数はREMOTEUNITだけで指定 |

保存済みパスワードは `********` と表示し、そのまま保存した場合は既存値を保持する。
空欄で保存するとパスワードを消去する。設定未保存時はパスワード欄も空欄。
省略した項目は現在値を保持する。未知の項目・長さ超過・制御文字・NULなどはエラーにし、設定を変更しない。接続先の有効性やTZ文字列の意味までパーサが検証するわけではない。

`名前=値` 形式、`SMB_SERVER` / `SMB_USER` / `SMB_PASSWORD` / `SMB_WORKGROUP`、
パスワードの `*` 表記も入力時は受け付ける。
x68kzremotedrvの `HDS0`、`REMOTE_BOOT`、`REMOTE_UNIT`、`FASTCONNECT` は
現在の設定項目には含めない。実カードのイメージ割当ては pscsi.ini / scsi.ini を使う。

## SMB 認証に使う時刻

NTLMv2の応答には、NTLMチャレンジの `MsvAvTimestamp` を優先して使う。チャレンジに有効な時刻がない場合は、SMBネゴシエーション応答の `SystemTime` を使用する。
`SystemTime` がゼロの場合はPicoの時計を使う。

## 時刻設定

タイムゾーンと追加の時刻補正は、SMB 接続設定から分けたブロックで表示する。

```text
# Time settings: POSIX timezone and additional adjustment in seconds.
TZ: JST-9
TADJUST: 0
# Automatic X68000 clock synchronization: 1=on, 0=off.
TIMESYNC: 0
```

`TZ` は POSIX 形式のタイムゾーン指定（最大63バイト）。既定値は `JST-9`。
SMB サーバから取得した UTC に9時間を加えた日本時間を X68k の GETINFO に返す。
例えば UTC 15:30 は日本時間の翌日00:30になる。`UTC0` を指定すると UTC のまま返す。
POSIX 形式の符号は UTC から地方時へ加算する値と逆なので、JST は `-9` と書く。
明示的な空欄も既定値 JST-9 として扱う。

`TADJUST` は追加の補正秒数で、既定値は0。日本時間への変換は TZ で行うため、
日本時間にする目的で TADJUST に32400を重ねて指定する必要はない。
例えば TZ が JST-9、TADJUST が60なら、UTCに9時間と60秒を加えて返す。

`TIMESYNC: 0` では X68000 ドライバの起動時に時計を自動設定しない。サーバ時刻の取得と GETINFO への日時返却は続けるため、`zremote server -s` での手動同期は可能。SMB ファイルの日時変換も従来どおり `TZ` を使う。既存のフラッシュ設定に TIMESYNC 項目がない場合は `0` を適用する。

`config.txt` からの変更は保存して再起動した後に反映する。`zremote server -t 秒数 -z TZ` と `zremote server -y 0|1` は時刻グループをその場で反映する。旧フラッシュ設定にTZ項目がない場合は、
他の保存済み設定はそのまま保持し、TZ の既定値 JST-9 を適用する。
サーバ時刻をまだ取得できていない場合は GETINFO の年を0として、時計を補正しない。

TZはCライブラリのlocaltime/mktimeにも設定するため、SMBファイルの日時をHuman68kへ変換する処理にも適用する。TADJUSTは取得した現在時刻だけの補正で、ファイル日時には加えない。

コマンドラインでの設定変更・即時反映・再起動条件は [zremotecli](zremotecli.md) を参照してください。

## 設定の初期化

`/erase/erase_config.txt` を上書き保存すると、設定を消去して再起動する。
`/erase/erase_all.txt` はファームウェアも含む全消去用。
実行条件と復帰方法は [仮想FATの初期化ファイル](virtual-fat.md#フラッシュの初期化) を参照。

ツールドライブの配置とSD起動からの初期設定は [ツールドライブ](tools-drive-design.md) を参照。
