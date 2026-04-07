#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>

#define SSDP_ADDR "239.255.255.250"
#define SSDP_PORT 1900
#define BUF_SIZE 4096
#define TIMEOUT_SEC 3

// 构造M-SEARCH查询包（搜索所有MediaRenderer设备）
const char* msearch_template = 
    "M-SEARCH * HTTP/1.1\r\n"
    "HOST: 239.255.255.250:1900\r\n"
    "MAN: \"ssdp:discover\"\r\n"
    "MX: 3\r\n"
    "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n"
    "\r\n";

// 从LOCATION头提取设备描述URL
char* extract_location(const char* response) {
    const char* loc = strstr(response, "LOCATION:");
    if (!loc) loc = strstr(response, "Location:");
    if (!loc) return NULL;
    
    loc += 9; // 跳过"LOCATION:" (或"Location:"都是9字节)
    while (*loc == ' ') loc++;
    
    const char* end = strstr(loc, "\r\n");
    if (!end) end = loc + strlen(loc);
    
    size_t len = end - loc;
    char* url = malloc(len + 1);
    strncpy(url, loc, len);
    url[len] = '\0';
    return url;
}

int main() {
    int sock;
    struct sockaddr_in addr, from;
    socklen_t from_len = sizeof(from);
    char buffer[BUF_SIZE];
    
    // 1. 创建UDP socket
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        perror("socket");
        return 1;
    }
    
    // 2. 设置允许广播/组播
    int reuse = 1;
    if (setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
        perror("setsockopt");
        close(sock);
        return 1;
    }
    
    // 3. 绑定本地端口
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(0); // 随机端口
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(sock);
        return 1;
    }
    
    // 4. 加入组播组（可选，但推荐）
    struct ip_mreq mreq;
    mreq.imr_multiaddr.s_addr = inet_addr(SSDP_ADDR);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
        perror("setsockopt IP_ADD_MEMBERSHIP");
        // 非致命错误，继续执行
    }
    
    // 5. 发送M-SEARCH请求
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(SSDP_PORT);
    addr.sin_addr.s_addr = inet_addr(SSDP_ADDR);
    
    printf("发送SSDP发现请求 (目标: %s:%d)...\n", SSDP_ADDR, SSDP_PORT);
    if (sendto(sock, msearch_template, strlen(msearch_template), 0,
               (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("sendto");
        close(sock);
        return 1;
    }
    
    // 6. 接收响应（带超时）
    struct timeval tv;
    tv.tv_sec = TIMEOUT_SEC;
    tv.tv_usec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    
    printf("等待设备响应 (超时%d秒)...\n\n", TIMEOUT_SEC);
    int found = 0;
    while (1) {
        ssize_t n = recvfrom(sock, buffer, BUF_SIZE - 1, 0,
                             (struct sockaddr*)&from, &from_len);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break; // 超时退出
            perror("recvfrom");
            break;
        }
        buffer[n] = '\0';
        
        // 检查是否是MediaRenderer响应
        if (strstr(buffer, "ST: urn:schemas-upnp-org:device:MediaRenderer:1") ||
            strstr(buffer, "ST: urn:schemas-upnp-org:service:AVTransport:1")) {
            
            char* location = extract_location(buffer);
            if (location) {
                printf("[发现设备] %s\n", inet_ntoa(from.sin_addr));
                printf("  描述文件URL: %s\n", location);
                
                // 注意：这不是直接投屏的URL。完整投屏需要解析描述XML，找到service/AVTransport/controlURL
                // 但很多电视支持简化方式：http://设备IP:端口/upnp/control/AVTransport
                // 下面输出一个常见格式的示例（不保证所有设备通用）
                char ip_str[16];
                strcpy(ip_str, inet_ntoa(from.sin_addr));
                // 尝试构造常见控制点URL（实际需从描述XML解析）
                printf("  可能投屏URL(示例): http://%s:9197/upnp/control/AVTransport\n", ip_str);
                printf("  或者: http://%s:5000/upnp/control/AVTransport\n\n", ip_str);
                
                free(location);
                found++;
            }
        }
    }
    
    if (found == 0) {
        printf("未发现支持DLNA投屏的设备。\n");
        printf("检查: 1.电视/盒子与手机在同一WiFi  2.电视开启了投屏/DLNA功能\n");
    } else {
        printf("共发现 %d 个设备。\n", found);
        printf("\n注意: 实际投屏URL需要从设备返回的XML描述文件中解析AVTransport的controlURL。\n");
        printf("但获取到设备IP后，也可以尝试常见端口(如:8000,8080,9197,5000,49000)的/upnp/control/AVTransport路径。\n");
    }
    
    close(sock);
    return 0;
}