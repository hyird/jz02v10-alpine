"""Check build inputs and board configuration without a running device."""
import ast
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
ETC = ROOT / "overlay/etc"


def check_kernel(version):
    config = set((ROOT / "kernel/config").read_text().splitlines())
    assert f"# Linux/arm64 {version} Kernel Configuration" in config, "Kernel version mismatch"
    required = """
        ARM64=y MMC_SDHCI_MSM=y EXT4_FS=y SQUASHFS=m SQUASHFS_ZLIB=y
        QCOM_WCNSS_PIL=m WCN36XX=m QCOM_Q6V5_MSS=m QCOM_BAM_DMUX=m RPMSG_WWAN_CTRL=m
        USB_CONFIGFS_RNDIS=y USB_CONFIGFS_ACM=y BT=y BT_QCOMSMD=m BT_QCA=m
        NFT_TPROXY=m NFT_SOCKET=m NF_TPROXY_IPV4=m NF_TPROXY_IPV6=m
        NF_SOCKET_IPV4=m NF_SOCKET_IPV6=m IP_MULTIPLE_TABLES=y IPV6_MULTIPLE_TABLES=y
        VIDEO_QCOM_VENUS=m
    """.split()
    missing = {f"CONFIG_{option}" for option in required} - config
    assert not missing, f"Missing kernel settings: {', '.join(sorted(missing))}"

    dts = (ROOT / "kernel/msm8916-thwc-jz02v10.dts").read_text()
    pins = dict(re.findall(r"gpios = <(\d+) GPIO_ACTIVE_HIGH>;\s*output-(low|high);", dts))
    assert pins == {"1": "high", "20": "low", "22": "low", "23": "low"}, pins


def check_inputs(branch):
    for path in (ROOT / "scripts").glob("*.py"):
        ast.parse(path.read_text(), filename=str(path))
    selection = json.loads((ROOT / "jz/collection.json").read_text())
    assert len(selection) == len(set(selection)), "Duplicate QMI messages"
    assert {"QMI_MESSAGE_WDS_BIND_DATA_PORT", "QMI_MESSAGE_WDA_SET_DATA_FORMAT"} <= set(selection)

    repos = (ETC / "apk/repositories").read_text().splitlines()
    for section in ("main", "community"):
        assert any(url.endswith(f"/{branch}/{section}") for url in repos), (branch, section)
    private = {"ap.conf", "apn-external", "shadow", "authorized_keys", "machine-id"}
    for path in (ROOT / "overlay").rglob("*"):
        assert not path.is_symlink() and path.name not in private, path
    firmware = {p.name for p in (ROOT / "board").iterdir() if p.suffix in {".bin", ".mbn", ".sqfs"}}
    assert firmware == {"radio.sqfs", "venus.mbn"}, firmware
    assert not list((ROOT / "partitions").rglob("persist.img")), "Private persist image in partitions/"
    assert "/dev/mmcblk0p12 /mnt/persist" in (ETC / "init.d/jz02-radio").read_text()
    rootfs = (ROOT / "scripts/rootfs.sh").read_text()
    assert "ln -s /mnt/persist/WCNSS_qcom_wlan_nv.bin" in rootfs
    assert "ttyGS0::respawn:" in rootfs


def check_access():
    ap = set((ETC / "jz02/hostapd.conf").read_text().splitlines())
    required = {"ssid=JZ02-V10", "driver=nl80211", "wpa=0", "wmm_enabled=1", "ieee80211n=1", "ap_isolate=1"}
    assert required <= ap, required - ap
    assert any(line.startswith("ht_capab=[HT40+]") for line in ap)
    assert not any("passphrase" in line or "psk=" in line for line in ap)
    assert "hostapd" in (ETC / "apk/world").read_text().splitlines()
    assert 'rc_need="jz02-usb"' in (ETC / "conf.d/sshd").read_text()
    assert "nft -f /etc/jz02/usb.nft &&" in (ETC / "init.d/jz02-usb").read_text()
    assert 'iifname != "usb0" ip daddr 192.168.68.1 drop' in (ETC / "jz02/usb.nft").read_text()
    assert "ListenAddress 192.168.68.1" in (ETC / "ssh/sshd_config.d/10-jz02.conf").read_text()
    assert "functions/acm.GS0" in (ROOT / "jz/usb.h").read_text()


def check_network():
    dns = (ETC / "dnsmasq.conf").read_text()
    for iface, tag, subnet, rules in (("usb", "usb", "68", "usb"), ("wlan", "hotspot", "78", "ap")):
        assert f"conf-file=/etc/jz02/dhcp-{iface}.conf" in dns, iface
        cfg = (ETC / f"jz02/dhcp-{iface}.conf").read_text()
        assert f"dhcp-range=tag:{iface}0,set:{tag}," in cfg, iface
        for option in (3, 6):
            assert f"dhcp-option=tag:{tag},{option},192.168.{subnet}.1" in cfg, (iface, option)
        nft = (ETC / f"jz02/{rules}.nft").read_text()
        assert f'ip saddr 192.168.{subnet}.0/24 oifname "wwan*" masquerade' in nft, rules
        assert f'iifname "{iface}0" oifname "wwan*"' in nft, rules
        assert f'oifname "{iface}0" drop' in nft, rules
    assert '"usb0" drop' not in (ETC / "jz02/ap.nft").read_text()
    assert not (ETC / "init.d/jz02-ap-dhcp").exists()


if __name__ == "__main__":
    check_kernel(sys.argv[1])
    check_inputs(sys.argv[2])
    check_access()
    check_network()
    print("OK: kernel, Bluetooth, TPROXY, external SIM, QMI, HT40 AP, ACM/RNDIS and shared DHCP")
