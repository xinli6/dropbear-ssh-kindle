Dropbear SSH + SFTP for Kindle (通用静态版)
=============================================

兼容机型
--------
单一静态安装包通吃以下越狱 Kindle：
- Kindle Voyage (5.13.x 软浮点 armel)
- Kindle 2024 / KT6 (5.20.x)
- Kindle Paperwhite 5 / PW5
- Kindle Scribe 2022
- 兼容 Paperwhite 4、Oasis 2/3 等机型

3 步安装
--------
1. 用数据线将 Kindle 连接电脑（MTP 机型可用官方 USB File Manager 或 Android File Transfer）。
2. 将本压缩包中的「extensions」和「documents」两个文件夹合并复制到 Kindle 根目录（本 README.txt 无需复制）。
3. 安全弹出后，直接在 Kindle 书库点击「Dropbear SSH」启动（或在 KUAL 菜单启动）。

默认连接信息
------------
- 端口：22
- 用户名：root
- 密码：26012601
- Kindle 根目录路径：/mnt/us/

使用提示
--------
- 打开应用自动启动 SSH + SFTP 服务并放行 Wi-Fi 防火墙 22 端口。
- 手机扫码界面二维码（或浏览器访问 http://<Kindle IP>:2280）可一键复制 SSH 登录命令、密码和 SFTP 地址。
- 点击「后台运行并退出」会干净回到 Kindle 主页并在后台保持 SSH/SFTP 运行；不用时再次打开点「停止 SSH 服务」即可关闭省电。
- iPhone 推荐使用 Documents by Readdle 或 UniFiles（免费支持同时保存多台 Kindle 的 SFTP 连接）；MacBook 可直接用终端 scp 或 FileZilla / Cyberduck。

卸载方法
--------
删除 Kindle 根目录下的以下 2 项即可彻底卸载：
1. extensions/dropbear-ssh/
2. documents/Dropbear-SSH.sh（及对应 .sdr 目录）

项目主页：https://github.com/xinli6/dropbear-ssh-kindle
