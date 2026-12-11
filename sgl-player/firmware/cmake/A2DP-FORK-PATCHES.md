# A2DP fork 的两处本地补丁（必须保留）

`cmake/a2dp_codecs.cmake` 会把
`$PLAYER_CODEC_FORK/esp-idf-v6.1-codecs/components/bt/host/bluedroid/`
拷进 build 目录。以下两处是**本地修改**，重新 clone fork（71071a7）会丢失，
丢失后「连蓝牙耳机」会立刻 panic：

    Guru Meditation Error: Core 0 panic'ed (Load address misaligned)
    MTVAL 0x1100000e   S0/FP 0x11000006
    调用链: bta_av_getcap_results -> bte_av_media_callback
            -> btc_a2dp_sink_reset_decoder (btc_a2dp_sink.c:568 memcpy)

## 1. bta/av/bta_av_aact.c — codec_info 必须用 tBTA_AV_MEDIA 包一层

`tBTA_AV_MEDIA` 是「指针联合体」（`UINT8 *codec_info`），回调读的是
`p_data->codec_info`。原代码在 AUDIO_SOURCE 分支里把 codec 字节数组的地址
直接强转成 `tBTA_AV_MEDIA *`，于是回调把 **codec 配置的头 4 个字节当成指针**
读出来（0x11000006），随后 memcpy 从该地址取 96 字节直接崩。

同文件另外两处（约 1287、1928 行）本来就是正确写法，照抄即可：

```c
else {
    /* UUID_SERVCLASS_AUDIO_SOURCE */
    if (p_scb->seps[p_scb->sep_idx].p_app_data_cback != NULL) {
        tBTA_AV_MEDIA arg;
        arg.codec_info = p_scb->cfg.codec_info;
        p_scb->seps[p_scb->sep_idx].p_app_data_cback(BTA_AV_MEDIA_CFG_EVT, &arg);
    }
}
```

## 2. btc/profile/std/a2dp/btc_a2dp_sink.c — sink 任务未启动时不要 post

`btc_a2dp_sink_reset_decoder()` 只用于 sink（接收）模式，但
`BTA_AV_MEDIA_SINK_CFG_EVT` 是 `BTA_AV_MEDIA_CFG_EVT` 的别名，只做
source（本机发到耳机）时这个回调同样会被调用，而 sink 媒体任务句柄是 NULL。
`osi_thread_post(NULL, ...)` 会踩空，所以在 malloc 之后加一层保护：

```c
    if (a2dp_sink_local_param.btc_aa_snk_task_hdl == NULL) {
        osi_free(p_buf);
        return;
    }
```

## 注意

`btc_av.c` 与 `btc_a2dp_sink.c` 每次 configure 都会由 cmake 从 fork 重新生成
（带 `file(CONFIGURE)` 文本替换），所以补丁必须落在 **fork** 上；只在
build 目录里改会在下一次 configure 时被覆盖。`bta_av_aact.c` 只在首次
configure 时整体拷贝，fork 改了之后已存在的 build 目录需要手动同步一次。
