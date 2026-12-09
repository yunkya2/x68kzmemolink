# 設定操作ごとのフラッシュ保存の動作

`zremote.x`（CUI）と設定画面（GUI、`settingui`）で設定を変更したときの、Picoのフラッシュへの保存と動作中設定への反映を項目別にまとめる。
「保存」はフラッシュへの書き込み、「反映」は動作中設定への適用を指す。
コマンドの使い方は [zremotecli](zremotecli.md)、APIは [フラッシュ設定と service 0 API](config-flash-design.md) を参照。

| 項目 | CUI (`zremote`) | GUI 項目確定 | GUI 終了 |
| --- | --- | --- | --- |
| WIFI_SSID | 保存＋Wi-Fi反映 (`wifi`) | 編集のみ（未保存） | 未確定なら破棄 |
| WIFI_PASSWORD | 同上 | SSIDと併せて保存＋Wi-Fi反映 | 保存済みのまま |
| SMB2_SERVER / WORKGROUP / USERNAME | 保存＋SMB反映 (`server`) | 編集のみ（未保存） | 未確定なら破棄 |
| SMB2_PASSWORD | 同上 | SMB 4項目を保存＋SMB反映 | 保存済みのまま |
| TZ / TADJUST / TIMESYNC | 保存＋時刻反映 (`server -t -z -y`) | 3項目を保存＋時刻反映 | 保存済みのまま |
| MIMIC / MIMICPAD | 保存のみ・要再起動 (`config -m` / `config -p`) | 保存のみ・要再起動 | 保存済みのまま |
| USBID | 保存のみ・要再起動 (`config -u`) | 保存のみ・要再起動 | 保存済みのまま |
| MIMICNAME | 保存のみ・要再起動 (`config -n`) | 保存のみ・要再起動 | 保存済みのまま |
| TOOLSDRIVE | 保存のみ・要再起動 (`config -t`) | 保存のみ・要再起動 | 保存済みのまま |
| REMOTEUNIT | 保存のみ・要再起動 (`mount -n`) | 保存のみ・要再起動 | 保存済みのまま |
| REMOTE0〜6（動作中ユニット） | 保存＋即時マウント/解除 (`mount` / `umount`) | 保存＋即時マウント（失敗時は値を戻す） | 保存済みのまま |
| REMOTE0〜6（動作中でない） | 設定不可 | 保存のみ（次回起動で有効） | 保存済みのまま |
| 全項目消去 | 消去・要再起動 (`erase`) | 消去＋Wi-Fi・SMBを即時切断。他の動作中設定の初期化には再起動が必要（「設定クリア」） | ― |

## 補足

- GUIは項目を確定した時点で保存する。終了時の保存操作はなく、「設定終了」と ESC は確認のみ。
- Wi-Fi・SMBは、各グループ最後の `PASSWORD`を確定するまで保存しない。途中の編集は、終了時に警告して破棄する。
- 動作中のユニットに対するREMOTEの保存は、即時マウントと同時に行う。マウントに失敗した場合は保存せず、編集中の値を元に戻す。
- 起動時設定用（BOOTSETTING版）のGUIでは、終了後に電源の再投入を促して停止する。
