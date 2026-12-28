# JZ02_V10 Alpine Linux

为搭载高通 MSM8916 的 JZ02_V10 随身 Wi-Fi 构建 **Alpine Linux 3.25.1 aarch64** 固件，内核为 **Linux 6.18.71-jz02v10**。设备使用外置 SIM，通过 Wi-Fi 热点和 USB 网卡共享 4G 网络。

**安装前**　确认设备能启动 ARM64 Linux，备份整盘，并核对 [14 个分区的布局](#分区布局)。分区位置不同的设备须先离线迁移数据，单独写入 GPT 会导致设备无法启动。

**默认访问权限**　热点开放，附近的人可以使用设备的 4G 流量。默认镜像允许通过 USB 以空密码登录 `root`。首次登录后请立即执行 `passwd` 设置密码，或在构建时指定 SSH 公钥。

## 功能

| 功能 | 配置 |
| --- | --- |
| 4G | 单个 C 程序 `jz`，精简 libqmi，WDA Raw IP、BAM-DMUX、IPv4 / IPv6 独立 WDS 会话、自动重连、APN 和流量统计 |
| Wi-Fi | WCN36xx，开机自动广播开放热点 `JZ02-V10`，2.4 GHz HT40+ 优先，网关 `192.168.78.1`，dnsmasq 和 nftables IPv4 NAT |
| USB | CDC ACM 串口与 RNDIS 同时启用，RNDIS 可独立开关。USB 网卡经 4G 上网，SSH 和 SFTP 仅限 USB 网段 |
| 视频 | Qualcomm Venus HFI 1xx，H.264 硬件编码和解码 |
| 系统 | OpenRC、BusyBox ntpd、swclock、中科大 Alpine v3.25 镜像源 |

CPU 以 998.4 MHz 原频运行。内核支持蓝牙、IPv4/IPv6 策略路由和 nftables TPROXY。OpenRC 独立启动 USB 服务，设备在注册蜂窝网络前即可通过 USB 管理。

## 构建固件

在 x86_64 Linux 的原生文件系统上构建，工作路径不能包含空格。构建脚本从源码编译内核、设备树、模块和 `jz`，从 Alpine Mini Root Filesystem 生成根文件系统。脚本联网下载指定版本的 Linux、Alpine 和 libqmi，并核对 SHA-256。APK 包来自 Alpine v3.25 的签名仓库。

- 编译工具需要 GCC、`aarch64-linux-gnu-` 交叉编译器和 binutils、make、patch、bc、flex、bison、libelf 和 OpenSSL 开发文件、Meson、Ninja、pkg-config、GLib 开发工具。
- 制镜像需要 Bash、Python 3.11+、curl、GNU tar、gzip、xz、kmod、apk-tools 3、`qemu-aarch64-static`、`mkbootimg`（支持 Android v0）、e2fsprogs、`unsquashfs`、`img2simg` 和 `simg2img`。宿主内核须支持用户命名空间内独立挂载 binfmt_misc，util-linux 的 `unshare` 须支持 UID/GID 范围映射。

在仓库根目录运行以下命令。构建脚本要求输出目录不存在，默认使用 `out/`。

```sh
sudo bash build.sh
```

如需让 SSH 仅接受公钥登录，可用以下命令构建。将路径换成自己的 Ed25519 公钥文件，脚本会把产物写入 `out-key/`。

```sh
sudo SSH_PUBKEY=/path/to/id_ed25519.pub bash build.sh out-key
```

| 默认输出 | 内容 |
| --- | --- |
| `out/JZ02_V10-Alpine.zip` | `boot.img`、Android sparse 格式的 ext4 `rootfs.img`、分区 CSV、主备 GPT、cdt、sbl1、rpm、tz、hyp 和校验清单 |
| `out/aboot.bin` | p11 镜像，SHA-256 见 ZIP 中的 `README.txt` |

## 分区布局

仅适用于 7,634,944 个 512 字节扇区的 eMMC。下表 LBA 均包含两端，[完整分区表](partitions/partitions.csv)列出每个分区的 PARTUUID 和属性。

| 分区 | LBA | 用途 |
| --- | --- | --- |
| 主 GPT（含保护 MBR） | 0–33 | 主分区表及 CRC |
| p1–p11 | 34–19,527 | 引导链及本机 sec、modemst1/2、fsc、fsg |
| p12 persist | 19,528–19,591 | 32 KiB 只读 SquashFS，每台设备单独生成 |
| p13 boot | 19,592–52,359 | Android 启动镜像，16 MiB |
| p14 rootfs | 52,360–7,634,910 | ext4，947,818 个 4 KiB 块，内核通过 PARTUUID 挂载 |
| 备 GPT | 7,634,911–7,634,943 | 备份分区表及 CRC |

分区之间无空隙。persist、boot、rootfs 的起点均按 4 KiB 对齐，末尾 7 个扇区属于 rootfs 分区，不足一个 ext4 块。

请保留本机的 `sec`、`modemst1`、`modemst2`、`fsc` 和 `fsg`。如果设备已使用上表布局且 p12 包含本机校准数据，升级时保留 p12，按需更新 `boot` 和 `rootfs`。

### 生成本机校准镜像

固件包不含校准文件。使用目标设备的原厂整盘备份或其 32 MiB ext4 `persist` 分区备份生成 p12 镜像。构建机需要 `debugfs`、`mksquashfs` 和 `unsquashfs`。请先创建输出目录，确保目标文件不存在。**生成的镜像仅供这台设备使用。**

```sh
sudo bash scripts/make-persist.sh /path/to/JZ02_V10_emmc_full.bin /private/persist.img
```

脚本以只读方式访问备份。输入整盘备份时，脚本先核对原厂 p24 的位置。脚本检查校准文件的长度和权限，生成 gzip SquashFS，再解包逐字节核对。

`jz02-radio` 在加载 WCNSS 前将 p12 只读挂载到 `/mnt/persist`。WLAN 固件通过符号链接读取其中的 `WCNSS_qcom_wlan_nv.bin`。蓝牙校准文件 `.bt_nv.bin` 也保存在该分区。

## 连接与管理

| 接口 | 连接方式 |
| --- | --- |
| USB 串口（CDC ACM） | 在 Windows 设备管理器中找到 COM 口，以 115200、8N1、无流控连接。按回车后输入 `root`。串口提供 Linux 登录终端，不显示内核早期日志。 |
| USB 网卡（RNDIS） | Windows 自动获取地址后，执行 `ssh root@192.168.68.1`。SSH 和 SFTP 仅允许通过 `usb0` 从 `192.168.68.0/24` 访问。 |
| Wi-Fi | 连接开放热点 `JZ02-V10`，网关为 `192.168.78.1`。热点在信道 6 优先使用 HT40+，受无线环境和监管限制时可回落到 20 MHz。执行 `iw dev wlan0 info` 查看实际带宽。 |

USB 和 Wi-Fi 共用一个 dnsmasq，各自提供 DHCP 和 DNS。两个网段都能经 4G 转发 IPv4 流量，网段之间禁止相互转发。

**使用公钥镜像时，请先通过 SSH 执行 `passwd` 设置串口登录密码，再关闭 RNDIS。** 执行 `jz rndis off` 可关闭 USB 网卡和 SSH，保留串口。通过串口执行 `jz rndis on` 可重新开启。切换会触发 USB 重新枚举，COM 号可能改变。重启后仍保留该设置。

在设备上查询蜂窝网络、USB、RNDIS 和 APN 的状态。

```sh
jz status
jz usb
jz rndis
jz apn
```

## 热点实机检查

[WCN36xx 热点关闭补丁](kernel/patches/04-wcn36xx-ap-stop.patch) 仅针对 WCNSS API 1.5.1.2 的单接口普通热点。热点停止后，驱动恢复仍在用的本机站点记录，使后续关闭网卡时的 `DEL_STA_SELF` 可以正常完成。

[发送回执补丁](kernel/patches/05-wcn36xx-tx-status.patch) 将等待固件回执的上限从 100 毫秒调至 500 毫秒。收到回执后，驱动立即恢复发送。如果回执丢失，发送队列可能比原来多等约 400 毫秒。定时器为下一帧重新启动后，上一帧的超时回调会直接退出。关闭网卡和处理回执时，驱动使用同一把锁取走待确认帧，避免重复上报。

通过 USB 登录并依次运行以下命令，可验证停止热点、关闭网卡和重新启用热点。测试会断开热点客户端。检查本轮新增日志中是否有 `hal_delete_sta_self` 或 `hal_add_sta_self` 错误。

```sh
rc-service jz02-ap stop
ip link set wlan0 down
rc-service jz02-ap start
iw dev wlan0 info
busybox dmesg -r | tail -n 30
```

验证时，先让手机重新连接热点并访问网页。通过 USB 登录后，运行 `iw dev wlan0 station dump` 和 `nft list chain ip jz02_ap forward`，确认有客户端接入，双向转发计数随访问增加。将 [radio-verify.sh](tests/radio-verify.sh) 复制到设备上运行，检查本次启动以来的内核日志。脚本本身不触发客户端接入。

## 构建机检查

在 Linux 构建机运行以下命令，检查脚本、内核配置、网络配置、固件校验值和分区表。无需连接设备。

```sh
bash tests/check.sh
```

## 源码导航

| 路径 | 内容 |
| --- | --- |
| [kernel](kernel) | 完整 Kconfig 配置、板级 DTS、按文件名顺序应用的[内核补丁](kernel/patches) |
| [jz](jz) | C 入口、QMI 事务、数据链路、USB、命令分发和 libqmi 消息清单 |
| [overlay](overlay) | Alpine 的 OpenRC、udev、dnsmasq、nftables、SSH 和 APK 配置 |
| [partitions](partitions) | 分区表及按分区长度补零的 [OpenStick v1](https://github.com/OpenStick/OpenStick/releases/tag/v1) 引导镜像 |
| [board](board) | 基带与 WCNSS 程序、Venus 固件、SHA-256 校验清单 |
| [scripts](scripts) | 构建内核和 jz，生成根文件系统，校验引导镜像、分区表及固件包 |
| [tests](tests) | 启动日志、供电与无线验收、Venus 合成图案回环测试 |
