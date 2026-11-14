// Sao chép file này thành secrets.h rồi điền thông tin thật.
// secrets.h nằm trong .gitignore, KHÔNG commit file đó lên GitHub.
#ifndef SECRETS_H
#define SECRETS_H

#define WIFI_SSID     "your-wifi"
#define WIFI_PASS     "your-password"
#define COREIOT_TOKEN "device-access-token-of-hub"

// Tài khoản cho các lệnh POST của web cục bộ (HTTP Basic auth, FW-12). ĐỔI mật khẩu này.
// Lưu ý: web chạy HTTP thường, mật khẩu chỉ được mã hóa base64, ai bắt gói trong LAN vẫn đọc được.
#define WEB_USER      "admin"
#define WEB_PASS      "doi-mat-khau-nay"

#endif
