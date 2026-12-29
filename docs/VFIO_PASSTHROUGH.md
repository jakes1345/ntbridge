# KVM + VFIO GPU Passthrough & Looking Glass

For games or apps that require **genuine Microsoft-signed Windows components** (such as locally installed encrypted Xbox Game Pass MSIXVC titles or strict kernel anti-cheat where vendors haven't enabled Linux support), the practical open-source hybrid path is running a stripped Windows VM inside Linux at near bare-metal speed via **KVM + VFIO + Looking Glass**.

## 1. Check Host Readiness

Run the built-in diagnostic on NTBridge OS (or directly from this repo):

```bash
./os/files/usr/bin/ntbridge-vm-check
```

You need:
1. CPU virtualization enabled in BIOS/UEFI (`VT-x` for Intel, `AMD-V` / `SVM` for AMD).
2. IOMMU enabled (`VT-d` or `AMD-Vi`) plus kernel arguments:
   - Intel: `intel_iommu=on iommu=pt`
   - AMD: `amd_iommu=on iommu=pt`
3. Ideally two GPUs (e.g., CPU iGPU for the Linux desktop + dedicated GPU for the Windows VM), or a single-GPU passthrough script.

## 2. Bind the Guest GPU to `vfio-pci`

Identify the GPU and its HDMI audio companion PCI IDs with `lspci -nn`, then configure `vfio-pci.ids=XXXX:YYYY,XXXX:ZZZZ` in kernel arguments and rebuild your initramfs (or apply via `rpm-ostree kargs` on NTBridge OS).

## 3. Create a Stripped Windows VM

Use `virt-manager` / `libvirt` with:
- Machine type: `q35` + `OVMF` (UEFI)
- CPU: `host-passthrough` with pinned cores
- Storage: `virtio-blk` or dedicated NVMe passthrough
- Shared memory (`ivshmem`) device for **Looking Glass**

## 4. Stream Frames with Looking Glass

Install the Looking Glass Host service inside the Windows VM and run the Looking Glass client on your Linux desktop to render the Windows framebuffer at near-zero latency without switching monitor inputs.

> Note: Some competitive anti-cheats actively detect hypervisors and refuse to run even inside KVM. For titles with vendor-enabled Proton support, running natively via Steam + Proton on NTBridge OS is always faster and simpler.
