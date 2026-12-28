#!/usr/bin/env bash
# Quick host-side checks. No board, network or root required.
set -euo pipefail
cd "$(dirname "$0")/.."
for s in build.sh scripts/*.sh tests/check.sh; do bash -n "$s"; done
for s in overlay/etc/init.d/* tests/dmesg-audit.sh tests/radio-verify.sh; do sh -n "$s"; done
for option in ARM64=y MMC_SDHCI_MSM=y EXT4_FS=y SQUASHFS=m SQUASHFS_ZLIB=y QCOM_WCNSS_PIL=m WCN36XX=m QCOM_Q6V5_MSS=m QCOM_BAM_DMUX=m RPMSG_WWAN_CTRL=m USB_CONFIGFS_RNDIS=y USB_CONFIGFS_ACM=y BT=y BT_QCOMSMD=m BT_QCA=m NFT_TPROXY=m NFT_SOCKET=m NF_TPROXY_IPV4=m NF_TPROXY_IPV6=m NF_SOCKET_IPV4=m NF_SOCKET_IPV6=m IP_MULTIPLE_TABLES=y IPV6_MULTIPLE_TABLES=y VIDEO_QCOM_VENUS=m; do
    grep -Fxq "CONFIG_$option" kernel/config
done
python3 - <<'PY'
import ast, json, pathlib, re
p = pathlib.Path
for f in p("scripts").glob("*.py"):
    ast.parse(f.read_text())
selection = json.loads(p("jz/collection.json").read_text())
assert len(selection) == len(set(selection))
assert {"QMI_MESSAGE_WDS_BIND_DATA_PORT", "QMI_MESSAGE_WDA_SET_DATA_FORMAT"} <= set(selection)
dts = p("kernel/msm8916-thwc-jz02v10.dts").read_text()
pins = dict(re.findall(r"gpios = <(\d+) GPIO_ACTIVE_HIGH>;\s*output-(low|high);", dts))
assert pins == {"1":"high", "20":"low", "22":"low", "23":"low"}
for f in p("overlay").rglob("*"):
    assert not f.is_symlink()
    assert f.name not in {"ap.conf", "apn-external", "shadow", "authorized_keys", "machine-id"}
assert {f.name for f in p("board").iterdir() if f.suffix in {".bin", ".mbn", ".sqfs"}} == {"radio.sqfs", "venus.mbn"}
assert not list(p("partitions").rglob("persist.img"))
etc = p("overlay/etc")
assert "/dev/mmcblk0p12 /mnt/persist" in (etc/"init.d/jz02-radio").read_text()
assert "ln -s /mnt/persist/WCNSS_qcom_wlan_nv.bin" in p("scripts/rootfs.sh").read_text()
ap = (etc/"jz02/hostapd.conf").read_text().splitlines()
assert {"ssid=JZ02-V10", "driver=nl80211", "wpa=0", "wmm_enabled=1", "ieee80211n=1", "ap_isolate=1"} <= set(ap)
assert any(line.startswith("ht_capab=[HT40+]") for line in ap)
assert not any("passphrase" in line or "psk=" in line for line in ap)
assert "hostapd" in (etc/"apk/world").read_text().splitlines()
assert 'rc_need="jz02-usb"' in (etc/"conf.d/sshd").read_text()
assert "nft -f /etc/jz02/usb.nft &&" in (etc/"init.d/jz02-usb").read_text()
assert 'iifname != "usb0" ip daddr 192.168.68.1 drop' in (etc/"jz02/usb.nft").read_text()
assert "ListenAddress 192.168.68.1" in (etc/"ssh/sshd_config.d/10-jz02.conf").read_text()
assert "ttyGS0::respawn:" in p("scripts/rootfs.sh").read_text()
assert "functions/acm.GS0" in p("jz/usb.h").read_text()
dns = (etc/"dnsmasq.conf").read_text()
for iface, tag in (("usb","usb"),("wlan","hotspot")):
    assert f"conf-file=/etc/jz02/dhcp-{iface}.conf" in dns
    cfg = (etc/f"jz02/dhcp-{iface}.conf").read_text()
    assert f"dhcp-range=tag:{iface}0,set:{tag}," in cfg
    subnet, rules = ("68", "usb") if iface == "usb" else ("78", "ap")
    for option in (3, 6):
        assert f"dhcp-option=tag:{tag},{option},192.168.{subnet}.1" in cfg
    nft = (etc/f"jz02/{rules}.nft").read_text()
    assert f'ip saddr 192.168.{subnet}.0/24 oifname "wwan*" masquerade' in nft
    assert f'iifname "{iface}0" oifname "wwan*"' in nft
    assert f'oifname "{iface}0" drop' in nft
assert '"usb0" drop' not in (etc/"jz02/ap.nft").read_text()
assert not (etc/"init.d/jz02-ap-dhcp").exists()
print("OK: kernel, Bluetooth, TPROXY, external SIM, QMI, HT40 AP, ACM/RNDIS and shared DHCP")
PY
(cd partitions && sha256sum --quiet -c SHA256SUMS)
(cd board && sha256sum --quiet -c SHA256SUMS)
python3 scripts/firmware.py check
cc -O2 -Wall -Werror -fsyntax-only tests/venus-proof.c
if [[ -n "${1:-}" ]]; then
    for f in kernel/patches/*.patch; do
        patch -d "$1" -p1 --dry-run --batch --fuzz=0 < "$f"
    done
fi
