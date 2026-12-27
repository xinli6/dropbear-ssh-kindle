# Dropbear SSH + SFTP for Kindle (`dropbear-ssh-kindle`)

专为越狱 Kindle 打造的**全机型通用静态版 Dropbear SSH 2024.86 + SFTP 服务端 + 300 PPI 原生墨水屏管理界面**，内置二维码一键复制网页，支持 MacBook（`ssh`/`scp`/Cyberduck/FileZilla）与 iPhone（Documents by Readdle / UniFiles / Owlfiles）无线传输与文件管理。

## 兼容机型
单一静态安装包（ARMv7 `arm-linux-musleabi` 零外部依赖）通吃以下越狱 Kindle：
- **Kindle Voyage**（5.13.x `armel`，解决社区 `armhf`/KPM 版不兼容问题）
- **Kindle 2024 / KT6**（5.20.x MTK `hwtcon`）
- **Kindle Paperwhite 5 / PW5**
- **Kindle Scribe 2022**
- 以及 Paperwhite 4、Oasis 2/3 等越狱机型

## 核心特性
- **Dropbear 2024.86 + 独立 SFTP 服务端（`gesftpserver`）**：原生 Dropbear 不含 SFTP，本项目内置静态编译的 `sftp-server`，开箱即用支持图形化 SFTP 客户端可视化管理整个 Kindle 文件系统。
- **零风险只读分区保护**：通过环境变量校验登录密码，**不修改 Kindle 只读分区 `/etc/shadow`**。
- **高颜值墨水屏界面**：清晰展示运行状态、Wi-Fi IP、默认端口（`22`）、用户名（`root`）、默认密码（`26012601`）与登录命令；退出时原样还原 `/dev/fb0` 主页画面，无花屏残影，并支持 **后台常驻运行**。
- **扫码一键复制**：界面自带二维码（临时局域网网页 `http://<Kindle IP>:2280`），手机扫码或电脑浏览器打开即可一键复制 **SSH 命令 / 登录密码 / SFTP 地址**。

## 3 步安装
1. 前往 [Releases](https://github.com/xinli6/dropbear-ssh-kindle/releases) 下载 `dropbear-ssh-kindle-v1.0.0-universal.zip` 并解压；
2. 将压缩包中的 `extensions` 与 `documents` 合并复制到 Kindle 根目录（无需复制 `README.txt`）；
3. 安全弹出 Kindle，在书库点击 **Dropbear SSH**（或在 KUAL 菜单中启动）即可使用。

## 默认连接信息
- **端口**：`22`
- **用户名**：`root`
- **密码**：`26012601`
- **Kindle 存储根目录**：`/mnt/us/`（对应插线后的 U 盘根目录）

## 客户端推荐
- **MacBook**：系统终端 `ssh root@<IP>` / `scp`，或免费图形客户端 **Cyberduck** / **FileZilla**（SFTP）
- **iPhone**：**Documents by Readdle**（免费支持多设备 SFTP + 解压）或 **UniFiles**（纯免费无广告不限连接数），也兼容 **Owlfiles**

## 卸载方法
删除 Kindle 根目录下的以下 2 项即可彻底卸载：
1. `extensions/dropbear-ssh/`
2. `documents/Dropbear-SSH.sh`（及对应 `.sdr` 目录）
