#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <pthread.h>
#include <signal.h>
#include <errno.h>
#include <time.h>

#define SSDP_ADDR "239.255.255.250"
#define SSDP_PORT 1900
#define HTTP_PORT 8081
#define BUF_SIZE 8192

#define DEVICE_UUID "0638c832-99f3-0140-abd3-1d590f86e805"
#define DEVICE_NAME "Kodi Media Center"

int ssdp_sock = -1;
int http_sock = -1;

// 获取本机IP地址
void get_local_ip(char* ip_out, int max_len) {
    strcpy(ip_out, "0.0.0.0");
    printf("[网络接口] 使用 IP: %s\n", ip_out);
}

// 发送HTTP响应
void send_http_response(int client_fd, int status_code, const char* content_type, const char* body) {
    char response[8192];
    snprintf(response, sizeof(response),
        "HTTP/1.1 %d OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %ld\r\n"
        "Server: Kodi/18.9 UPnP/1.0\r\n"
        "Connection: close\r\n"
        "\r\n"
        "%s",
        status_code, content_type, body ? strlen(body) : 0, body ? body : "");
    send(client_fd, response, strlen(response), 0);
}

// 生成设备描述XML
void generate_description_xml(char* xml_out, int max_len, const char* local_ip) {
    snprintf(xml_out, max_len,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
        "<root configId=\"9800491\" xmlns=\"urn:schemas-upnp-org:device-1-0\" xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">\r\n"
        "  <specVersion>\r\n"
        "    <major>1</major>\r\n"
        "    <minor>1</minor>\r\n"
        "  </specVersion>\r\n"
        "  <device>\r\n"
        "    <deviceType>urn:schemas-upnp-org:device:MediaRenderer:1</deviceType>\r\n"
        "    <friendlyName>%s</friendlyName>\r\n"
        "    <manufacturer>XBMC Foundation</manufacturer>\r\n"
        "    <manufacturerURL>http://kodi.tv/</manufacturerURL>\r\n"
        "    <modelDescription>Kodi - Media Renderer</modelDescription>\r\n"
        "    <modelName>Kodi</modelName>\r\n"
        "    <modelNumber>21.0-BETA1</modelNumber>\r\n"
        "    <modelURL>http://kodi.tv/</modelURL>\r\n"
        "    <UDN>uuid:%s</UDN>\r\n"
        "    <presentationURL>http://%s:%d/</presentationURL>\r\n"
        "    <dlna:X_DLNADOC xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">DMR-1.50</dlna:X_DLNADOC>\r\n"
        "    <serviceList>\r\n"
        "      <service>\r\n"
        "        <serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType>\r\n"
        "        <serviceId>urn:upnp-org:serviceId:AVTransport</serviceId>\r\n"
        "        <SCPDURL>/AVTransport/scpd.xml</SCPDURL>\r\n"
        "        <controlURL>/AVTransport/control.xml</controlURL>\r\n"
        "        <eventSubURL>/AVTransport/event.xml</eventSubURL>\r\n"
        "      </service>\r\n"
        "      <service>\r\n"
        "        <serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType>\r\n"
        "        <serviceId>urn:upnp-org:serviceId:ConnectionManager</serviceId>\r\n"
        "        <SCPDURL>/ConnectionManager/scpd.xml</SCPDURL>\r\n"
        "        <controlURL>/ConnectionManager/control.xml</controlURL>\r\n"
        "        <eventSubURL>/ConnectionManager/event.xml</eventSubURL>\r\n"
        "      </service>\r\n"
        "      <service>\r\n"
        "        <serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType>\r\n"
        "        <serviceId>urn:upnp-org:serviceId:RenderingControl</serviceId>\r\n"
        "        <SCPDURL>/RenderingControl/scpd.xml</SCPDURL>\r\n"
        "        <controlURL>/RenderingControl/control.xml</controlURL>\r\n"
        "        <eventSubURL>/RenderingControl/event.xml</eventSubURL>\r\n"
        "      </service>\r\n"
        "    </serviceList>\r\n"
        "  </device>\r\n"
        "</root>\r\n",
        DEVICE_NAME, DEVICE_UUID, local_ip, HTTP_PORT);
}

// 解码HTML实体
void decode_html_entities(char* str) {
    char* src = str;
    char* dst = str;
    while (*src) {
        if (strncmp(src, "&amp;", 5) == 0) {
            *dst++ = '&';
            src += 5;
        } else if (strncmp(src, "&lt;", 4) == 0) {
            *dst++ = '<';
            src += 4;
        } else if (strncmp(src, "&gt;", 4) == 0) {
            *dst++ = '>';
            src += 4;
        } else if (strncmp(src, "&quot;", 6) == 0) {
            *dst++ = '"';
            src += 6;
        } else if (strncmp(src, "&apos;", 6) == 0) {
            *dst++ = '\'';
            src += 6;
        } else {
            *dst++ = *src++;
        }
    }
    *dst = '\0';
}

// 处理HTTP请求
void handle_http_request(int client_fd, struct sockaddr_in* client_addr) {
    char buffer[BUF_SIZE];
    
    ssize_t n = recv(client_fd, buffer, sizeof(buffer)-1, 0);
    if (n <= 0) {
        close(client_fd);
        return;
    }
    buffer[n] = '\0';
    
    // 解析请求行
    char* method = buffer;
    char *body=0;
    char* path = strchr(buffer, ' ');
    if (!path) {
        close(client_fd);
        return;
    }
    *path = '\0';
    path++;
    body=path;
    
    char* version = strchr(path, ' ');
    if (version) {
        *version = '\0';
        body=version+1;
    }
    
    printf("[HTTP] %s %s from %s:%d\n", method, path, 
           inet_ntoa(client_addr->sin_addr), ntohs(client_addr->sin_port));
    
    // 找到 HTTP body 的起始位置（跳过 HTTP 头）

    
    // 处理不同路径
    if (strcmp(path, "/description.xml") == 0 || strcmp(path, "/") == 0) {
        char local_ip[16];
        get_local_ip(local_ip, sizeof(local_ip));
        char xml[8192];
        generate_description_xml(xml, sizeof(xml), local_ip);
        send_http_response(client_fd, 200, "text/xml", xml);
    }
    else if (strstr(path, "scpd.xml")) {
        const char* scpd_xml = 
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\">"
            "<actionList>"
            "<action>"
            "<name>SetAVTransportURI</name>"
            "<argumentList>"
            "<argument><name>InstanceID</name><direction>in</direction><relatedStateVariable>InstanceID</relatedStateVariable></argument>"
            "<argument><name>CurrentURI</name><direction>in</direction><relatedStateVariable>AVTransportURI</relatedStateVariable></argument>"
            "<argument><name>CurrentURIMetaData</name><direction>in</direction><relatedStateVariable>AVTransportURIMetaData</relatedStateVariable></argument>"
            "</argumentList>"
            "</action>"
            "<action><name>Play</name><argumentList><argument><name>InstanceID</name><direction>in</direction></argument><argument><name>Speed</name><direction>in</direction></argument></argumentList></action>"
            "<action><name>Stop</name><argumentList><argument><name>InstanceID</name><direction>in</direction></argument></argumentList></action>"
            "<action><name>Pause</name><argumentList><argument><name>InstanceID</name><direction>in</direction></argument></argumentList></action>"
            "</actionList>"
            "<serviceStateTable>"
            "<stateVariable><name>InstanceID</name><dataType>ui4</dataType></stateVariable>"
            "<stateVariable><name>AVTransportURI</name><dataType>string</dataType></stateVariable>"
            "</serviceStateTable>"
            "</scpd>";
        send_http_response(client_fd, 200, "text/xml", scpd_xml);
    }
    else if ((strstr(path, "AVTransport") || strstr(path, "control.xml")) && strcmp(method, "POST") == 0) {
        printf("\n========================================\n");
        printf("[投屏命令] 收到AVTransport请求\n");
        printf("路径: %s\n", path);
      //  printf("内容:\n%s\n",body);
        // 在 body 中搜索 <CurrentURI>
        char video_url[4096] = {0};
        char* current_uri_start = strstr(body, "<CurrentURI>");
        
        if (current_uri_start) {
            current_uri_start += 12;  // 跳过 "<CurrentURI>"
            char* current_uri_end = strstr(current_uri_start, "</CurrentURI>");
            if (current_uri_end) {
                int len = current_uri_end - current_uri_start;
                if (len > 0 && len < sizeof(video_url) - 1) {
                    strncpy(video_url, current_uri_start, len);
                    video_url[len] = '\0';
                    
                    // 解码HTML实体
                    decode_html_entities(video_url);
                    
                    printf("[视频URL] %s\n", video_url);
                    
                }
            } else {
                printf("[视频URL] 未找到 </CurrentURI> 结束标签\n");
            }
        } else {
            printf("[视频URL] 未找到 <CurrentURI> 标签\n");
        }
        printf("========================================\n\n");
        
        // 返回成功响应
        const char* soap_response = 
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
            "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
            "<s:Body>"
            "<u:SetAVTransportURIResponse xmlns:u=\"urn:schemas-upnp-org:service:AVTransport:1\">"
            "</u:SetAVTransportURIResponse>"
            "</s:Body>"
            "</s:Envelope>";
        send_http_response(client_fd, 200, "text/xml", soap_response);
    }
    else {
        send_http_response(client_fd, 200, "text/html", "<html><body>Kodi Media Renderer</body></html>");
    }
    
    close(client_fd);
}

// HTTP服务器线程
void* http_server_thread(void* arg) {
    http_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (http_sock < 0) {
        perror("HTTP socket");
        return NULL;
    }
    
    int reuse = 1;
    setsockopt(http_sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(HTTP_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    
    if (bind(http_sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("HTTP bind");
        close(http_sock);
        return NULL;
    }
    
    if (listen(http_sock, 5) < 0) {
        perror("HTTP listen");
        close(http_sock);
        return NULL;
    }
    
    printf("[HTTP] 监听端口 %d\n", HTTP_PORT);
    
    while (1) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int client_fd = accept(http_sock, (struct sockaddr*)&client_addr, &addr_len);
        if (client_fd < 0) continue;
        
        handle_http_request(client_fd, &client_addr);
    }
    
    return NULL;
}

// 发送SSDP NOTIFY
void send_ssdp_notify() {
    char notify[2048];
    char local_ip[16];
    get_local_ip(local_ip, sizeof(local_ip));
    
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_port = htons(SSDP_PORT);
    addr.sin_addr.s_addr = inet_addr(SSDP_ADDR);
    
    // 发送MediaRenderer宣告
    snprintf(notify, sizeof(notify),
        "NOTIFY * HTTP/1.1\r\n"
        "HOST: 239.255.255.250:1900\r\n"
        "CACHE-CONTROL: max-age=1800\r\n"
        "LOCATION: http://%s:%d/description.xml\r\n"
        "SERVER: Kodi/18.9 UPnP/1.0\r\n"
        "NT: urn:schemas-upnp-org:device:MediaRenderer:1\r\n"
        "NTS: ssdp:alive\r\n"
        "USN: uuid:%s::urn:schemas-upnp-org:device:MediaRenderer:1\r\n"
        "\r\n",
        local_ip, HTTP_PORT, DEVICE_UUID);
    sendto(ssdp_sock, notify, strlen(notify), 0, (struct sockaddr*)&addr, sizeof(addr));
    
    // 发送rootdevice宣告
    snprintf(notify, sizeof(notify),
        "NOTIFY * HTTP/1.1\r\n"
        "HOST: 239.255.255.250:1900\r\n"
        "CACHE-CONTROL: max-age=1800\r\n"
        "LOCATION: http://%s:%d/description.xml\r\n"
        "SERVER: Kodi/18.9 UPnP/1.0\r\n"
        "NT: upnp:rootdevice\r\n"
        "NTS: ssdp:alive\r\n"
        "USN: uuid:%s::upnp:rootdevice\r\n"
        "\r\n",
        local_ip, HTTP_PORT, DEVICE_UUID);
    sendto(ssdp_sock, notify, strlen(notify), 0, (struct sockaddr*)&addr, sizeof(addr));
}

// SSDP响应线程
void* ssdp_response_thread(void* arg) {
    ssdp_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (ssdp_sock < 0) {
        perror("SSDP socket");
        return NULL;
    }
    
    int reuse = 1;
    setsockopt(ssdp_sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    #ifdef SO_REUSEPORT
    setsockopt(ssdp_sock, SOL_SOCKET, SO_REUSEPORT, &reuse, sizeof(reuse));
    #endif
    
    // 绑定到特定网卡
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    strcpy(ifr.ifr_name, "wlan1");
    setsockopt(ssdp_sock, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof(ifr));
    
    char local_ip[16];
    get_local_ip(local_ip, sizeof(local_ip));
    
    struct in_addr local_if;
    inet_aton(local_ip, &local_if);
    setsockopt(ssdp_sock, IPPROTO_IP, IP_MULTICAST_IF, &local_if, sizeof(local_if));
    
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(SSDP_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    
    if (bind(ssdp_sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("SSDP bind");
        close(ssdp_sock);
        return NULL;
    }
    
    struct ip_mreq mreq;
    mreq.imr_multiaddr.s_addr = inet_addr(SSDP_ADDR);
    mreq.imr_interface.s_addr = inet_addr(local_ip);
    setsockopt(ssdp_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
    
    printf("[SSDP] 已加入组播 %s:%d (接口IP: %s)\n", SSDP_ADDR, SSDP_PORT, local_ip);
    
    time_t last_notify = 0;
    char buffer[BUF_SIZE];
    
    while (1) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(ssdp_sock, buffer, sizeof(buffer)-1, MSG_DONTWAIT,
                         (struct sockaddr*)&from, &from_len);
        
        if (n > 0) {
            buffer[n] = '\0';
            if (strstr(buffer, "M-SEARCH")) {
                usleep(50000);
                send_ssdp_notify();
                printf("[SSDP] 响应搜索来自 %s\n", inet_ntoa(from.sin_addr));
            }
        }
        
        time_t now = time(NULL);
        if (now - last_notify >= 30) {
            send_ssdp_notify();
            last_notify = now;
        }
        
        usleep(100000);
    }
    
    return NULL;
}

int main() {
    printf("========================================\n");
    printf("DLNA MediaRenderer 接收程序\n");
    printf("功能：接收微信投屏，输出视频URL\n");
    printf("========================================\n\n");
    
    signal(SIGPIPE, SIG_IGN);
    
    char local_ip[16];
    get_local_ip(local_ip, sizeof(local_ip));
    printf("[本机IP] %s\n", local_ip);
    printf("[设备名] %s\n", DEVICE_NAME);
    printf("[HTTP端口] %d\n\n", HTTP_PORT);
    
    pthread_t ssdp_thread, http_thread;
    
    if (pthread_create(&ssdp_thread, NULL, ssdp_response_thread, NULL) != 0) {
        perror("pthread_create ssdp");
        return 1;
    }
    
    if (pthread_create(&http_thread, NULL, http_server_thread, NULL) != 0) {
        perror("pthread_create http");
        return 1;
    }
    
    printf("[运行中] 现在可以用微信投屏到此设备\n");
    printf("设备名称: %s\n", DEVICE_NAME);
    printf("按 Ctrl+C 退出\n\n");
    
    pthread_join(ssdp_thread, NULL);
    pthread_join(http_thread, NULL);
    
    return 0;
}