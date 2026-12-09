# zremote GUIの接続状態と画面更新

参照元は `x68kzremotedrv` の **`main-zusb` (`e936dbfa`)**。MemoLinkZの変更前は `develop` (`6ddedcd`) を基準とする。

## 参照元の状態遷移

Pico側の `src/connect.c` が `sysstatus` を更新し、`src/vd_command.c` の `CMD_GETSTATUS` がその値を返す。

| 状態 | 進入条件と次の処理 |
| --- | --- |
| `STAT_WIFI_DISCONNECTED` (0) | 初期状態。SSIDが空、またはWi-Fi接続失敗でもここに戻る。 |
| `STAT_WIFI_CONNECTING` (1) | `connection(CONNECT_WIFI)` がWi-Fi接続を開始する。接続関数のタイムアウトは30秒。 |
| `STAT_WIFI_CONNECTED` (2) | Wi-Fi接続成功。SMBサーバが未設定ならここに留まり、設定済みならSMB接続へ進む。SMB接続失敗時もここに戻る。 |
| `STAT_SMB2_CONNECTING` (3) | `connection()` が `IPC$` への接続を試す。 |
| `STAT_SMB2_CONNECTED` (4) | `IPC$` 接続成功。サーバ時刻を取り、`IPC$` を閉じる。`disconnectall()` で既存のドライブを外した直後にも設定される。 |
| `STAT_CONFIGURED` (5) | `mountall()` がリモートディレクトリとリモートHDSの全エントリを処理し終えた時点。個々のマウントの戻り値はここでは判定しないため、全件成功を意味しない。 |

`connect_task()` は起動時にWi-Fiから接続し、SMBが接続済みなら `mountall()` を呼ぶ。設定変更時は `CMD_SETCONFIG` の接続モードでタスクに通知し、`disconnectall()` → 指定グループの接続 → `mountall()` の順で処理する。`keepalive_task()` は別タスクで、状態4以上のときに共有を保守する。

`driver/settingui.c` はキー待ち中に約2秒ごとに `CMD_GETSTATUS` を呼び、値が変わると再描画し、非表示になった項目からカーソルを移す。接続設定画面では状態1でWi-Fiを「接続中」、状態2からSMB欄を表示し、状態3でSMBを「接続中」、状態4以上で「接続済」とリモート設定への入口を表示する。状態4と5で接続ラベルは同じだが、4→5でも再描画条件は成立する。状態1・3では Enter による項目操作を抑止する。起動時の画面選択には状態4以上かどうかを使う。Pico側では状態5が仮想ディスクのリモート起動データ公開にも使われる。

## MemoLinkZの変更前

[network.c](../src/network.c) の `ml_network_task()` は `ready`、`connecting`、`wifi_ready` から `ml_remote_state()` の戻り値を作る。[service.c](../src/service.c) の `CMD_GETSTATUS` はこれを `net` に格納し、稼働中のSMBドライブ数と設定フラグを別に返す。

| Pico側の `net` | `zr_sysstatus()` の変換 | 画面への影響 |
| --- | --- | --- |
| `VD_NET_DISABLED` (0) | `ZR_STAT_WIFI_DISCONNECTED` | Wi-Fi未接続。未設定やWi-Fi接続失敗後も含む。 |
| `VD_NET_CONNECTING` (1) | `ZR_STAT_SMB2_CONNECTING` | Wi-Fi接続中でもWi-Fi「接続済」、SMB「接続中」と描画する。 |
| `VD_NET_READY` (2) | `ZR_STAT_SMB2_CONNECTED` | SMB「接続済」とリモートディレクトリ欄を表示する。 |
| `VD_NET_WIFI_READY` (3) | `ZR_STAT_WIFI_CONNECTED` | Wi-Fi接続済、SMB未接続。サーバ未設定とSMB失敗後の再試行待ちを含む。 |

`ZR_STAT_WIFI_CONNECTING` は描画分岐と `XTEST` に存在するが、実機の `zr_sysstatus()` からは返らない。`ZR_STAT_CONFIGURED` は未定義。`connect_roots()` はWi-Fi接続後、各マウント先の共有に直接接続してディレクトリを検証する。無効なマウント先は飛ばし、共有から時刻を取得できなかった場合に `IPC$` を試す。一連の処理を終えて初めて `ready = true` になる。このため、サーバとのSMB接続成立とマウント準備完了が外部から区別できない。失敗時は接続中フラグを下ろし、ネットワークタスクは次の周期で再試行する。

[settingui.c](../tools/settingui.c) は参照元と同様に表示用の状態が変わったときだけ再描画するが、状態を変換した時点で情報が失われる。単一画面のSMB設定欄は状態2以上、リモート欄は状態4以上が条件。Wi-FiパスワードまたはSMBサーバ欄を確定すると、対象グループの設定を保存して `CMD_APPLYCONFIG` で反映し、ネットワークタスクが接続をやり直す。変更前のGUIは `zr_apply()` の戻り値を確認していなかった。設定保存済みや再起動待ちを表すフラグは接続状態とは別物。

## MemoLinkZの実装

1. **Picoで接続段階を明示する。** Wi-Fi接続を呼ぶ直前に「Wi-Fi接続中」、成功後に「Wi-Fi接続済」、最初のSMB接続の直前に「SMB接続中」とする。SMB共有への接続が最初に成功した時点で「SMB接続済／準備中」、マウントと時刻取得を処理し終えたら「準備完了」とする。マウント先がなければ `IPC$` の成功が接続成立点になる。既存の共有へのSMB接続が成立してもディレクトリ検証に失敗する場合は、接続成立と当該ドライブの利用可否を別々に扱う。参照元のように毎回 `IPC$` を先に開く必要はない。
2. **失敗と設定反映の遷移を決める。** Wi-Fi失敗・リンク断は「Wi-Fi未接続」、SMB失敗後の再試行待ちは「Wi-Fi接続済」に戻す。Wi-Fi設定反映時はリンクを張り直す段階、SMB設定反映時はWi-Fiを維持してSMBを張り直す段階へ移る。時刻設定の反映で接続段階は変えない。設定済みのパスやユニット数は保持し、個々の失敗は未マウント扱いとする。共有準備がすべて失敗した場合も、実際に完了した段階だけを報告する。
3. **詳細状態をGETSTATUSで返す。** `res_getstatus` は `net` と、`flags` のビット0〜2のフラグに加え、`flags` のビット4〜6に詳細状態を載せる。詳細値1〜6を表の6段階（`VD_PHASE_*`）に対応させる。GUIとCLIはこの値をそのまま使い、0または未定義値は「Wi-Fi未接続」として扱う。応答は4バイト。`ready` はI/O可否として維持し、表示状態はネットワークタスクが更新して `GETSTATUS` からロック待ちなしで読める形にする。
4. **GUIの画面条件を状態に対応させる。** [zremotecomm.c](../tools/zremotecomm.c) の `zr_sysstatus()` は詳細状態（`VD_PHASE_*`）を返す。準備完了は `VD_PHASE_CONFIGURED`。SMB欄はWi-Fi接続済から、リモート欄の編集は準備完了から許可する。SMB接続成立後の準備中は表示を区別する。次のポーリングまでに複数段階を通過することは許容し、短い段階を見せるための待機は入れない。「設定終了」とESCは接続状態にかかわらず利用可能とし、設定反映エラーはGUIで通知する。

CLIでもWi-Fi接続済とSMB接続中を分け、SMB共有の準備中を表示する。

現在のGUIではWi-Fi・SMBともに `PASSWORD` 欄の確定でグループ全体を反映する。SMB欄の順序は `SERVER → WORKGROUP → USERNAME → PASSWORD`。

現在のGUIは接続設定とリモートドライブ設定の2画面に分かれる。リモート設定への移動と編集は準備完了時に可能で、リモートドライブ設定画面では接続状態にかかわらず「サーバ設定へ」を選べる。「設定終了」は両画面で選べる。通常版GUIは両画面でESCによる終了に対応する。

接続設定画面では、詳細設定の枠の右上に現在の通信路を「SCSI接続」または「ZUSB接続」と表示する。
