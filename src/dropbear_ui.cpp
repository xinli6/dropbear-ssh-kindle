#include "core/json.hpp"
#include "core/log.hpp"
#include "hal/display.hpp"
#include "hal/input.hpp"
#include "render/canvas.hpp"
#include "render/font_engine.hpp"
#include "render/qrcode.hpp"
#include "weread/http_client.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <netinet/in.h>
#include <signal.h>
#include <string>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace {

constexpr const char* kAppVersion = "v1.1.0";
constexpr const char* kSshPass = "26012601";
constexpr int kSshPort = 22;
constexpr int kCopyWebPort = 2280;
constexpr const char* kBinDir = "/mnt/us/extensions/dropbear-ssh/bin";
constexpr const char* kRunDir = "/tmp/dropbear-ssh";
constexpr const char* kKeyDir = "/mnt/us/extensions/dropbear-ssh/keys";
constexpr const char* kPidFile = "/tmp/dropbear-ssh/dropbear.pid";

std::string run_cmd_trim(const char* cmd) {
    FILE* fp = ::popen(cmd, "r");
    if (!fp) return "";
    char buf[256] = {};
    std::string out;
    if (std::fgets(buf, sizeof(buf), fp)) out = buf;
    ::pclose(fp);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    return out;
}

std::string get_wifi_ip() {
    std::string ip = run_cmd_trim(
        "ifconfig wlan0 2>/dev/null | sed -n 's/.*inet addr:\\([0-9.]*\\).*/\\1/p' | head -n 1");
    if (ip.empty()) {
        ip = run_cmd_trim(
            "ip -4 addr show wlan0 2>/dev/null | sed -n 's/.*inet \\([0-9.]*\\)\\/.*/\\1/p' | head -n 1");
    }
    return ip;
}

bool is_ssh_running() {
    std::string r = run_cmd_trim("pidof dropbear 2>/dev/null");
    if (!r.empty()) return true;
    FILE* fp = std::fopen(kPidFile, "r");
    if (!fp) return false;
    int pid = 0;
    bool alive = (std::fscanf(fp, "%d", &pid) == 1 && pid > 1 && ::kill(pid, 0) == 0);
    std::fclose(fp);
    return alive;
}

void open_iptables_port(int port) {
    char cmd[256];
    std::snprintf(cmd, sizeof(cmd),
                  "iptables -C INPUT -i wlan0 -p tcp --dport %d -j ACCEPT 2>/dev/null || "
                  "iptables -I INPUT 1 -i wlan0 -p tcp --dport %d -j ACCEPT 2>/dev/null",
                  port, port);
    (void)std::system(cmd);
}

void close_iptables_port(int port) {
    char cmd[256];
    std::snprintf(cmd, sizeof(cmd),
                  "iptables -D INPUT -i wlan0 -p tcp --dport %d -j ACCEPT 2>/dev/null",
                  port);
    (void)std::system(cmd);
}

bool start_ssh_service() {
    if (is_ssh_running()) {
        open_iptables_port(kSshPort);
        return true;
    }
    char cmd[1024];
    std::snprintf(
        cmd, sizeof(cmd),
        "mkdir -p %s %s && "
        "cp -f %s/dropbearmulti %s/dropbearmulti && chmod +x %s/dropbearmulti && "
        "ln -sf %s/dropbearmulti %s/dropbear && "
        "ln -sf %s/dropbearmulti %s/dropbearkey && "
        "ln -sf %s/dropbearmulti %s/scp && "
        "([ -f %s/sftp-server ] && cp -f %s/sftp-server %s/sftp-server && chmod +x %s/sftp-server || true) && "
        "([ -f %s/ed25519_host_key ] || %s/dropbearkey -t ed25519 -f %s/ed25519_host_key >/dev/null 2>&1)",
        kRunDir, kKeyDir,
        kBinDir, kRunDir, kRunDir,
        kRunDir, kRunDir,
        kRunDir, kRunDir,
        kRunDir, kRunDir,
        kBinDir, kBinDir, kRunDir, kRunDir,
        kKeyDir, kRunDir, kKeyDir);
    (void)std::system(cmd);

    open_iptables_port(kSshPort);

    std::snprintf(
        cmd, sizeof(cmd),
        "DROPBEAR_KINDLE_PASS='%s' PATH=%s:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin "
        "%s/dropbear -r %s/ed25519_host_key -p %d -P %s >/dev/null 2>&1",
        kSshPass, kRunDir, kRunDir, kKeyDir, kSshPort, kPidFile);
    (void)std::system(cmd);
    usleep(180000);
    return is_ssh_running();
}

void stop_ssh_service() {
    (void)std::system("killall dropbear 2>/dev/null || true");
    FILE* fp = std::fopen(kPidFile, "r");
    if (fp) {
        int pid = 0;
        if (std::fscanf(fp, "%d", &pid) == 1 && pid > 1) {
            ::kill(pid, 15);
        }
        std::fclose(fp);
    }
    std::remove(kPidFile);
    close_iptables_port(kSshPort);
    usleep(120000);
}

// ---- Minimal zlib ZIP extractor for OTA updates ----
uint16_t rd_le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
}

bool extract_zip_entry(const std::string& zip_path,
                       const std::function<bool(const std::string&)>& matcher,
                       const std::string& out_path) {
    FILE* fp = std::fopen(zip_path.c_str(), "rb");
    if (!fp) return false;
    std::fseek(fp, 0, SEEK_END);
    long file_size = std::ftell(fp);
    if (file_size < 22) { std::fclose(fp); return false; }

    long search_len = std::min<long>(file_size, 65557);
    std::vector<uint8_t> tail(static_cast<size_t>(search_len));
    std::fseek(fp, file_size - search_len, SEEK_SET);
    (void)std::fread(tail.data(), 1, tail.size(), fp);

    long eocd_pos = -1;
    for (long i = search_len - 22; i >= 0; --i) {
        if (rd_le32(tail.data() + i) == 0x06054b50u) { eocd_pos = i; break; }
    }
    if (eocd_pos < 0) { std::fclose(fp); return false; }

    uint16_t num_entries = rd_le16(tail.data() + eocd_pos + 10);
    uint32_t cd_size = rd_le32(tail.data() + eocd_pos + 12);
    uint32_t cd_offset = rd_le32(tail.data() + eocd_pos + 16);

    std::vector<uint8_t> cd(cd_size);
    std::fseek(fp, static_cast<long>(cd_offset), SEEK_SET);
    if (std::fread(cd.data(), 1, cd.size(), fp) != cd.size()) { std::fclose(fp); return false; }

    uint16_t method = 0;
    uint32_t comp_size = 0;
    uint32_t local_off = 0;
    bool found = false;
    size_t pos = 0;
    for (uint16_t i = 0; i < num_entries && pos + 46 <= cd.size(); ++i) {
        if (rd_le32(cd.data() + pos) != 0x02014b50u) break;
        uint16_t m = rd_le16(cd.data() + pos + 10);
        uint32_t cs = rd_le32(cd.data() + pos + 20);
        uint16_t name_len = rd_le16(cd.data() + pos + 28);
        uint16_t extra_len = rd_le16(cd.data() + pos + 30);
        uint16_t comment_len = rd_le16(cd.data() + pos + 32);
        uint32_t loff = rd_le32(cd.data() + pos + 42);
        if (pos + 46 + name_len <= cd.size()) {
            std::string fname(reinterpret_cast<const char*>(cd.data() + pos + 46), name_len);
            if (fname.find("__MACOSX") == std::string::npos && matcher(fname)) {
                method = m; comp_size = cs; local_off = loff; found = true; break;
            }
        }
        pos += 46 + name_len + extra_len + comment_len;
    }
    if (!found) { std::fclose(fp); return false; }

    uint8_t lhdr[30];
    std::fseek(fp, static_cast<long>(local_off), SEEK_SET);
    if (std::fread(lhdr, 1, 30, fp) != 30 || rd_le32(lhdr) != 0x04034b50u) { std::fclose(fp); return false; }
    uint16_t lname_len = rd_le16(lhdr + 26);
    uint16_t lextra_len = rd_le16(lhdr + 28);
    std::fseek(fp, static_cast<long>(local_off + 30 + lname_len + lextra_len), SEEK_SET);

    FILE* out = std::fopen(out_path.c_str(), "wb");
    if (!out) { std::fclose(fp); return false; }

    bool ok = false;
    uint8_t in_buf[32768], out_buf[32768];
    if (method == 0) {
        uint32_t rem = comp_size;
        ok = true;
        while (rem > 0) {
            size_t chunk = std::min<size_t>(rem, sizeof(in_buf));
            if (std::fread(in_buf, 1, chunk, fp) != chunk || std::fwrite(in_buf, 1, chunk, out) != chunk) {
                ok = false; break;
            }
            rem -= static_cast<uint32_t>(chunk);
        }
    } else if (method == 8) {
        z_stream zs{};
        if (inflateInit2(&zs, -MAX_WBITS) == Z_OK) {
            uint32_t rem = comp_size;
            int ret = Z_OK;
            while (rem > 0 && ret != Z_STREAM_END) {
                size_t chunk = std::min<size_t>(rem, sizeof(in_buf));
                size_t got = std::fread(in_buf, 1, chunk, fp);
                if (got == 0) break;
                rem -= static_cast<uint32_t>(got);
                zs.next_in = in_buf;
                zs.avail_in = static_cast<uInt>(got);
                do {
                    zs.next_out = out_buf;
                    zs.avail_out = sizeof(out_buf);
                    ret = inflate(&zs, Z_NO_FLUSH);
                    if (ret != Z_OK && ret != Z_STREAM_END) break;
                    size_t have = sizeof(out_buf) - zs.avail_out;
                    if (have > 0 && std::fwrite(out_buf, 1, have, out) != have) { ret = Z_ERRNO; break; }
                } while (zs.avail_out == 0);
            }
            ok = (ret == Z_STREAM_END);
            inflateEnd(&zs);
        }
    }
    std::fclose(out);
    std::fclose(fp);
    if (!ok) std::remove(out_path.c_str());
    return ok;
}

bool is_valid_elf(const std::string& p, long min_bytes) {
    struct stat st{};
    if (::stat(p.c_str(), &st) != 0 || st.st_size < min_bytes) return false;
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    uint8_t m[4] = {};
    bool ok = (std::fread(m, 1, 4, f) == 4 && m[0] == 0x7F && m[1] == 'E' && m[2] == 'L' && m[3] == 'F');
    std::fclose(f);
    return ok;
}

bool is_newer_semver(const std::string& cur_tag, const std::string& remote_tag) {
    auto parse = [](const std::string& s) {
        std::vector<int> v;
        size_t i = 0;
        while (i < s.size() && !std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
        while (i < s.size()) {
            int n = 0; bool any = false;
            while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) { n = n * 10 + (s[i] - '0'); any = true; ++i; }
            if (any) v.push_back(n);
            if (i < s.size() && s[i] == '.') ++i; else break;
        }
        while (v.size() < 3) v.push_back(0);
        return v;
    };
    auto a = parse(cur_tag), b = parse(remote_tag);
    for (size_t i = 0; i < 3; ++i) if (b[i] != a[i]) return b[i] > a[i];
    return false;
}

struct OtaState {
    bool checked = false;
    bool has_update = false;
    bool installed = false;
    std::string latest_tag;
    std::string download_url;
};

bool check_ota(wr::HttpClient& http, OtaState& st, std::string& msg) {
    auto r = http.get("https://api.github.com/repos/xinli6/dropbear-ssh-kindle/releases/latest",
                      {{"User-Agent", "dropbear-ssh-kindle"}, {"Accept", "application/vnd.github+json"}});
    if (!r.ok()) {
        msg = "检查更新失败，请检查 Wi-Fi (" + (r.error.empty() ? std::to_string(r.status_code) : r.error) + ")";
        return false;
    }
    wr::Json j;
    if (!wr::Json::parse(r.body, j) || !j.is_object()) {
        msg = "更新响应解析失败";
        return false;
    }
    st.latest_tag = j["tag_name"].as_string();
    st.download_url.clear();
    if (j["assets"].is_array()) {
        for (const auto& a : j["assets"].as_array()) {
            if (!a.is_object()) continue;
            std::string nm = a["name"].as_string();
            if (nm.size() > 4 && nm.substr(nm.size() - 4) == ".zip") {
                st.download_url = a["browser_download_url"].as_string();
                break;
            }
        }
    }
    st.checked = true;
    st.has_update = !st.latest_tag.empty() && !st.download_url.empty() && is_newer_semver(kAppVersion, st.latest_tag);
    if (st.has_update) {
        msg = "发现新版本 " + st.latest_tag + "，点击右上角按钮立即无线更新";
    } else {
        msg = "已是最新版本 (" + std::string(kAppVersion) + ")";
    }
    return true;
}

bool install_ota(wr::HttpClient& http, OtaState& st, std::string& msg) {
    std::string zip_tmp = "/tmp/dropbear_update.zip";
    std::string err;
    if (!http.download_file(st.download_url, zip_tmp, nullptr, &err)) {
        msg = "下载更新失败: " + err;
        return false;
    }
    auto replace_bin = [&](const std::string& suffix, const std::string& name, long min_sz, bool check_elf) -> bool {
        std::string tmp_p = std::string(kBinDir) + "/" + name + ".new";
        std::string dst_p = std::string(kBinDir) + "/" + name;
        bool ok = extract_zip_entry(zip_tmp, [&](const std::string& fn) {
            return fn.size() >= suffix.size() && fn.substr(fn.size() - suffix.size()) == suffix;
        }, tmp_p);
        if (!ok) return false;
        if (check_elf && !is_valid_elf(tmp_p, min_sz)) {
            std::remove(tmp_p.c_str());
            return false;
        }
        ::chmod(tmp_p.c_str(), 0755);
        return std::rename(tmp_p.c_str(), dst_p.c_str()) == 0;
    };

    bool ok_ui = replace_bin("/bin/dropbear_ui", "dropbear_ui", 100000, true);
    (void)replace_bin("/bin/dropbearmulti", "dropbearmulti", 100000, true);
    (void)replace_bin("/bin/sftp-server", "sftp-server", 50000, true);
    (void)replace_bin("/bin/start.sh", "start.sh", 10, false);
    std::remove(zip_tmp.c_str());
    if (!ok_ui) {
        msg = "解压校验失败，未替换程序";
        return false;
    }
    st.installed = true;
    st.has_update = false;
    msg = "已更新至 " + st.latest_tag + "！退出重进即生效";
    return true;
}

// Lightweight HTTP server on :2280 so scanning the QR code on iPhone/Mac opens a 1-tap copy page!
class CopyWebServer {
public:
    void start(const std::string& ip) {
        ip_ = ip;
        stop_ = false;
        open_iptables_port(kCopyWebPort);
        th_ = std::thread([this]() { serve(); });
    }

    void update_ip(const std::string& ip) { ip_ = ip; }

    void shutdown() {
        stop_ = true;
        if (srv_fd_ >= 0) {
            ::shutdown(srv_fd_, SHUT_RDWR);
            ::close(srv_fd_);
            srv_fd_ = -1;
        }
        if (th_.joinable()) th_.join();
        close_iptables_port(kCopyWebPort);
    }

private:
    void serve() {
        srv_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (srv_fd_ < 0) return;
        int opt = 1;
        ::setsockopt(srv_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(kCopyWebPort);
        if (::bind(srv_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
            ::listen(srv_fd_, 4) != 0) {
            ::close(srv_fd_);
            srv_fd_ = -1;
            return;
        }
        while (!stop_) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(srv_fd_, &fds);
            timeval tv{0, 250000};
            if (::select(srv_fd_ + 1, &fds, nullptr, nullptr, &tv) <= 0) continue;
            int cfd = ::accept(srv_fd_, nullptr, nullptr);
            if (cfd < 0) continue;
            char req[512];
            (void)::recv(cfd, req, sizeof(req) - 1, 0);

            std::string ip = ip_.empty() ? "192.168.1.x" : ip_;
            std::string ssh_cmd = "ssh root@" + ip;
            std::string sftp_url = "sftp://root@" + ip + ":22";
            std::string html =
                "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                "<title>Kindle Dropbear SSH 一键复制</title>"
                "<style>"
                "body{font-family:-apple-system,BlinkMacSystemFont,sans-serif;background:#f5f5f7;margin:0;padding:24px;color:#111;}"
                ".card{max-width:460px;margin:0 auto;background:#fff;border-radius:18px;padding:24px;box-shadow:0 6px 24px rgba(0,0,0,.08);}"
                "h1{font-size:22px;margin:0 0 6px;}p.sub{color:#666;margin:0 0 20px;font-size:14px;}"
                ".row{background:#f7f7f9;border-radius:12px;padding:14px;margin-bottom:14px;}"
                ".lbl{font-size:12px;color:#666;margin-bottom:4px;}"
                ".val{font-family:ui-monospace,SFMono-Regular,monospace;font-size:16px;font-weight:600;word-break:break-all;margin-bottom:10px;}"
                "button{width:100%;padding:12px;border:0;border-radius:10px;background:#111;color:#fff;font-size:15px;font-weight:600;cursor:pointer;}"
                "button:active{opacity:.8;}"
                "#toast{position:fixed;bottom:28px;left:50%;transform:translateX(-50%);background:#111;color:#fff;padding:10px 20px;border-radius:99px;font-size:14px;opacity:0;transition:opacity .2s;}"
                "</style></head><body><div class='card'>"
                "<h1>Dropbear SSH · " + std::string(kAppVersion) + "</h1>"
                "<p class='sub'>默认端口 22 · 支持 SSH / SCP / SFTP</p>"
                "<div class='row'><div class='lbl'>SSH 登录命令</div><div class='val' id='c1'>" + ssh_cmd + "</div>"
                "<button onclick=\"cp('c1','SSH 命令')\">一键复制登录命令</button></div>"
                "<div class='row'><div class='lbl'>登录密码（用户名 root）</div><div class='val' id='c2'>" + std::string(kSshPass) + "</div>"
                "<button onclick=\"cp('c2','登录密码')\">一键复制密码</button></div>"
                "<div class='row'><div class='lbl'>SFTP 连接地址（推荐免费客户端 UniFiles）</div><div class='val' id='c3'>" + sftp_url + "</div>"
                "<button onclick=\"cp('c3','SFTP 地址')\">一键复制 SFTP 地址</button></div>"
                "</div><div id='toast'>已复制</div>"
                "<script>function cp(id,name){var t=document.getElementById(id).textContent;"
                "if(navigator.clipboard){navigator.clipboard.writeText(t).then(function(){show(name+' 已复制');});}"
                "else{var ta=document.createElement('textarea');ta.value=t;document.body.appendChild(ta);ta.select();document.execCommand('copy');document.body.removeChild(ta);show(name+' 已复制');}}"
                "function show(m){var e=document.getElementById('toast');e.textContent=m;e.style.opacity=1;setTimeout(function(){e.style.opacity=0;},1800);}</script>"
                "</body></html>";

            std::string resp =
                "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                "Connection: close\r\nContent-Length: " + std::to_string(html.size()) + "\r\n\r\n" + html;
            (void)::send(cfd, resp.data(), resp.size(), 0);
            ::close(cfd);
        }
    }

    std::string ip_;
    std::atomic<bool> stop_{false};
    int srv_fd_ = -1;
    std::thread th_;
};

} // namespace

int main() {
    auto display = wr::create_display();
    if (!display || !display->init()) return 1;

    auto input = wr::create_input();
    if (input) input->init(display->width(), display->height());

    wr::Canvas canvas(display->width(), display->height());
    wr::FontEngine font;
    font.init("");
    wr::HttpClient http;

    // Paint UI FIRST (zero blank white screen!), then start SSH service & update status pill
    bool running = is_ssh_running();
    std::string ip = get_wifi_ip();

    CopyWebServer web;
    OtaState ota;
    std::string toast = running ? "" : "正在启动 SSH / SFTP 服务...";
    bool app_running = true;
    bool dirty = true;
    bool full_refresh = true;
    bool need_autostart = !running;

    auto render_ui = [&]() {
        const int W = canvas.width();
        const int H = canvas.height();
        canvas.clear(255);

        // Top Header Bar: [Dropbear SSH  v1.1.0]  ...  [检查更新] [退出]
        font.draw_text(canvas, 44, 72, "Dropbear SSH", 40, 0, true);
        font.draw_text(canvas, 326, 72, kAppVersion, 26, 80);

        int qx = W - 36 - 108;
        int ux = qx - 16 - 156;
        std::string ulbl = ota.has_update ? ("更新 " + ota.latest_tag) : "检查更新";
        if (ota.has_update) {
            canvas.fill_rect(ux, 26, 156, 58, 0);
            int ulw = font.measure_width(ulbl, 26, true);
            font.draw_text(canvas, ux + (156 - ulw) / 2, 65, ulbl, 26, 255, true);
        } else {
            canvas.stroke_rect(ux, 26, 156, 58, 2, 40);
            int ulw = font.measure_width(ulbl, 26, true);
            font.draw_text(canvas, ux + (156 - ulw) / 2, 65, ulbl, 26, 0, true);
        }

        canvas.stroke_rect(qx, 26, 108, 58, 2, 0);
        int qlw = font.measure_width("退出", 28, true);
        font.draw_text(canvas, qx + (108 - qlw) / 2, 65, "退出", 28, 0, true);

        canvas.fill_rect(0, 108, W, 3, 0);

        // 1. Status Card (y: 138..288)
        int cx = 52, cw = W - 104;
        canvas.fill_rect(cx + 6, 144, cw, 144, 215);
        canvas.fill_rect(cx, 138, cw, 144, 255);
        canvas.stroke_rect(cx, 138, cw, 144, 3, 0);

        if (running) {
            canvas.fill_rect(cx + 32, 174, 232, 54, 0);
            std::string st = "● 服务运行中";
            int sw = font.measure_width(st, 28, true);
            font.draw_text(canvas, cx + 32 + (232 - sw) / 2, 211, st, 28, 255, true);
            font.draw_text(canvas, cx + 292, 211, "SSH / SFTP 端口 22 已开启", 30, 0, true);
        } else {
            canvas.stroke_rect(cx + 32, 174, 232, 54, 2, 60);
            std::string st = "○ 服务已停止";
            int sw = font.measure_width(st, 28, true);
            font.draw_text(canvas, cx + 32 + (232 - sw) / 2, 211, st, 28, 50, true);
            font.draw_text(canvas, cx + 292, 211, "点击下方按钮一键启动服务", 30, 60);
        }

        std::string sub = ip.empty() ? "未检测到 Wi-Fi，请先打开 Kindle 无线网络"
                                     : "点右上角「退出」将停止服务；点右下角可后台常驻";
        font.draw_text(canvas, cx + 34, 260, sub, 24, 80);

        // 2. Connection Details Card (y: 318..680)
        int iy = 318, ih = 362;
        canvas.stroke_rect(cx, iy, cw, ih, 2, 0);
        canvas.fill_rect(cx, iy, cw, 62, 240);
        canvas.draw_hline(cx, iy + 62, cw, 0);
        font.draw_text(canvas, cx + 28, iy + 43, "连接信息（默认端口 22）", 28, 0, true);

        std::string ip_show = ip.empty() ? "未连接 Wi-Fi" : ip;
        std::string cmd_show = ip.empty() ? "ssh root@<Kindle IP>" : ("ssh root@" + ip);
        struct Row { const char* k; std::string v; bool bold; };
        Row rows[4] = {
            {"主机 IP",  ip_show,              true},
            {"用户名",   "root",               false},
            {"登录密码", std::string(kSshPass), true},
            {"登录命令", cmd_show,             true},
        };
        for (int i = 0; i < 4; ++i) {
            int ry = iy + 62 + i * 74;
            if (i > 0) canvas.draw_hline(cx + 24, ry, cw - 48, 200);
            font.draw_text(canvas, cx + 28, ry + 50, rows[i].k, 28, 70);
            font.draw_text_clipped(canvas, cx + 200, ry + 50, cw - 224, rows[i].v, 32, 0, rows[i].bold);
        }

        // 3. QR Code One-Click Copy Card (y: 716..1094)
        int qy = 716, qh = 376;
        canvas.stroke_rect(cx, qy, cw, qh, 2, 0);
        font.draw_text(canvas, cx + 28, qy + 46, "手机 / 电脑扫码一键复制命令与密码", 30, 0, true);
        canvas.draw_hline(cx + 24, qy + 66, cw - 48, 190);

        std::string copy_url = ip.empty() ? "http://192.168.1.1:2280" : ("http://" + ip + ":2280");
        wr::QrCode qr;
        int qr_size = 264;
        int qr_x = cx + 36;
        int qr_y = qy + 88;
        if (!ip.empty() && wr::QrCode::encode_text(copy_url, qr)) {
            canvas.fill_rect(qr_x, qr_y, qr_size, qr_size, 255);
            canvas.stroke_rect(qr_x, qr_y, qr_size, qr_size, 2, 160);
            qr.draw(canvas, qr_x + qr_size / 2, qr_y + qr_size / 2, qr_size - 20);
        } else {
            canvas.stroke_rect(qr_x, qr_y, qr_size, qr_size, 2, 140);
            font.draw_text(canvas, qr_x + 44, qr_y + 142, "请先连 Wi-Fi", 28, 90);
        }

        int tx = qr_x + qr_size + 40;
        int tw = cx + cw - tx - 28;
        font.draw_text_clipped(canvas, tx, qy + 126, tw, "打开方式：", 28, 0, true);
        font.draw_text_clipped(canvas, tx, qy + 170, tw, "1. 手机扫码或浏览器访问：", 26, 40);
        font.draw_text_clipped(canvas, tx, qy + 212, tw, copy_url, 26, 0, true);
        font.draw_text_clipped(canvas, tx, qy + 262, tw, "2. 页面内置 3 个一键复制按钮：", 26, 40);
        font.draw_text_clipped(canvas, tx, qy + 302, tw, "• SSH 登录命令", 26, 40);
        font.draw_text_clipped(canvas, tx, qy + 338, tw, "• 登录密码 & SFTP 地址", 26, 40);

        // Toast feedback
        if (!toast.empty()) {
            int tw2 = font.measure_width(toast, 26);
            font.draw_text_clipped(canvas, std::max(44, (W - tw2) / 2), H - 278, W - 88, toast, 26, 30);
        }

        // 4. Bottom Action Buttons (y: H - 244 .. H - 144)
        int btn_y = H - 244, btn_h = 98, gap = 28;
        int btn_w = (cw - gap) / 2;

        if (running) {
            canvas.stroke_rect(cx, btn_y, btn_w, btn_h, 3, 0);
            std::string l1 = "停止 SSH 服务";
            int lw = font.measure_width(l1, 32, true);
            font.draw_text(canvas, cx + (btn_w - lw) / 2, btn_y + 62, l1, 32, 0, true);
        } else {
            canvas.fill_rect(cx, btn_y, btn_w, btn_h, 0);
            std::string l1 = "启动 SSH 服务";
            int lw = font.measure_width(l1, 32, true);
            font.draw_text(canvas, cx + (btn_w - lw) / 2, btn_y + 62, l1, 32, 255, true);
        }

        int rx = cx + btn_w + gap;
        if (running) {
            canvas.fill_rect(rx, btn_y, btn_w, btn_h, 0);
            std::string l2 = "后台运行并退出";
            int lw = font.measure_width(l2, 32, true);
            font.draw_text(canvas, rx + (btn_w - lw) / 2, btn_y + 62, l2, 32, 255, true);
        } else {
            canvas.stroke_rect(rx, btn_y, btn_w, btn_h, 3, 0);
            std::string l2 = "退出";
            int lw = font.measure_width(l2, 32, true);
            font.draw_text(canvas, rx + (btn_w - lw) / 2, btn_y + 62, l2, 32, 0, true);
        }

        // Footer with current version
        std::string foot = std::string("Dropbear SSH for Kindle · ") + kAppVersion + " · SSH / SCP / SFTP";
        int fw = font.measure_width(foot, 22);
        font.draw_text(canvas, (W - fw) / 2, H - 50, foot, 22, 100);

        display->present(canvas.data(), full_refresh ? wr::RefreshMode::FullFlash : wr::RefreshMode::QualityPartial);
        full_refresh = false;
        dirty = false;
    };

    bool web_started = false;
    while (app_running) {
        if (dirty) render_ui();
        if (need_autostart) {
            need_autostart = false;
            running = start_ssh_service();
            ip = get_wifi_ip();
            if (!web_started) { web.start(ip); web_started = true; }
            toast = running ? "" : "SSH 启动失败，请点击重试";
            dirty = true;
            continue;
        }
        if (!web_started) {
            web.start(ip);
            web_started = true;
        }
        wr::InputEvent ev = input ? input->poll(400) : wr::InputEvent{};
        if (ev.type == wr::EventType::Quit || ev.type == wr::EventType::Sleep) {
            app_running = false;
            break;
        }
        if (ev.type == wr::EventType::Tap) {
            const int W = display->width();
            const int H = display->height();
            int qx = W - 36 - 108;
            int ux = qx - 16 - 156;
            // Top bar buttons
            if (ev.y < 110) {
                if (ev.x >= qx - 8) {
                    // Top-right [退出]: stop SSH service cleanly and exit!
                    if (running) stop_ssh_service();
                    app_running = false;
                    break;
                } else if (ev.x >= ux - 8 && ev.x < qx - 8) {
                    if (ota.has_update) {
                        toast = "正在下载并安装 " + ota.latest_tag + "...";
                        render_ui();
                        install_ota(http, ota, toast);
                    } else {
                        toast = "正在检查 GitHub 最新版本...";
                        render_ui();
                        check_ota(http, ota, toast);
                    }
                    dirty = true;
                    continue;
                }
            }
            // Tap status card -> refresh IP & service status
            if (ev.y >= 138 && ev.y <= 290) {
                ip = get_wifi_ip();
                running = is_ssh_running();
                web.update_ip(ip);
                toast = ip.empty() ? "未获取到 Wi-Fi IP" : ("已刷新 IP: " + ip);
                dirty = true;
                continue;
            }
            // Bottom action buttons
            int btn_y = H - 244;
            if (ev.y >= btn_y - 12 && ev.y <= btn_y + 110) {
                if (ev.x < W / 2) {
                    if (running) {
                        stop_ssh_service();
                        running = is_ssh_running();
                        toast = "SSH / SFTP 服务已停止";
                    } else {
                        running = start_ssh_service();
                        ip = get_wifi_ip();
                        web.update_ip(ip);
                        toast = running ? "SSH / SFTP 服务已启动" : "启动失败，请重试";
                    }
                    dirty = true;
                } else {
                    // Bottom-right [后台运行并退出]: leave SSH running in background!
                    app_running = false;
                    break;
                }
            }
        }
    }

    web.shutdown();
    if (input) input->shutdown();
    display->shutdown();
    return 0;
}
