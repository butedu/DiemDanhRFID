#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// ====== Chân phần cứng (khớp sơ đồ Wokwi) ======
#define BUZZER_PIN   14   // còi/buzzer
#define GREEN_LED    26   // LED xanh: granted
#define RED_LED      25   // LED đỏ: denied
#define RELAY_PIN    27   // relay: mô phỏng mở cổng

// ====== WiFi (Wokwi: SSID công cộng, mật khẩu trống) ======
const char* ssid     = "Wokwi-GUEST";
const char* password = "";

// ====== URL Web App (Apps Script) nhận dữ liệu JSON ======
const char* scriptUrl =
  "https://script.google.com/macros/s/AKfycbzZ16JOMCEW8MKWtujgukj3MTBRsfJGe5_tls1YR8kmBvDeO3nCjsJaVlSkuhvxZ0o7/exec";

// ====== Cấu hình thông tin thiết bị (ghi kèm vào Sheet) ======
const char* deviceName = "ESP32_SIM_01";

// ====== Danh sách UID hợp lệ (whitelist) ======
const char* validUIDs[] = {
  "12 34 56 78",
  "A1 B2 C3 D4",
  "99 AA BB CC",
  "FE DC BA 98"
};
const size_t NUM_UIDS = sizeof(validUIDs) / sizeof(validUIDs[0]);

// ---------- Helpers: kiểm tra định dạng & quyền ----------
static inline bool isHexChar(char c) {
  // true nếu c là ký tự hex: 0-9 A-F a-f
  return (c >= '0' && c <= '9') ||
         (c >= 'A' && c <= 'F') ||
         (c >= 'a' && c <= 'f');
}

bool isValidHexUID(const String& s) {
  // Đúng mẫu "XX XX XX XX": 11 ký tự, dấu cách ở vị trí 2,5,8
  if (s.length() != 11) return false;
  for (int i = 0; i < 11; i++) {
    if (i == 2 || i == 5 || i == 8) {
      if (s.charAt(i) != ' ') return false;
    } else {
      if (!isHexChar(s.charAt(i))) return false;
    }
  }
  return true;
}

bool isAllowed(String uid) {
  // So khớp với whitelist, không phân biệt hoa/thường
  uid.toUpperCase();
  for (size_t i = 0; i < NUM_UIDS; i++) {
    String v = validUIDs[i];
    v.toUpperCase();
    if (uid.equals(v)) return true;
  }
  return false;
}

// ---------- WiFi: kết nối với timeout ~15s ----------
void wifiConnect() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.begin(ssid, password);
  Serial.print("Dang ket noi WiFi");
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 15000) {
    delay(300);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("\nDa ket noi! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nKhong ket noi duoc WiFi!");
  }
}

// ---------- POST JSON qua HTTPS + theo redirect 30x ----------
bool postJsonSecureFollowRedirect(String url, const String& json, String* outResp = nullptr) {
  // Thử tối đa 3 lần (ví dụ gặp 302 redirect của Google)
  for (int attempt = 0; attempt < 3; attempt++) {
    WiFiClientSecure client;
    client.setInsecure();  
                          

    HTTPClient http;
    http.begin(client, url);                      // bắt đầu kết nối HTTPS tới URL
    http.addHeader("Content-Type", "application/json");
    http.setConnectTimeout(10000);               // timeout 10s
    const char* headerKeys[] = {"Location"};     // để đọc URL mới khi bị redirect
    http.collectHeaders(headerKeys, 1);

    int code = http.POST(json);                  // gửi payload JSON (POST)
    Serial.print("HTTP POST code: "); Serial.println(code);

    if (code == 200) {                           // OK
      if (outResp) *outResp = http.getString();  // đọc body JSON trả về (nếu cần)
      http.end();
      return true;
    }

    // Nếu là redirect 30x -> đọc header Location rồi POST lại sang URL đích
    if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
      String newUrl = http.header("Location");
      Serial.print("Redirect to: "); Serial.println(newUrl);
      http.end();
      if (newUrl.length() > 0) { url = newUrl; continue; }
      else { Serial.println("Khong tim thay header Location!"); return false; }
    }

    // Lỗi khác -> in mã lỗi & (nếu có) body trả về để debug
    Serial.print("HTTP error: "); Serial.println(http.errorToString(code));
    if (code > 0) {
      String body = http.getString();
      if (body.length()) { Serial.print("Server response: "); Serial.println(body); }
    }
    http.end();
    return false;
  }
  Serial.println("Qua so lan redirect, huy POST.");
  return false;
}

// ---------- Gửi log lên Apps Script / Google Sheet ----------
bool sendToSheet(const String& uid, const String& status, bool capture=false) {
  // capture=true khi denied: báo server “chụp ảnh & lưu”
  wifiConnect();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Chua co WiFi, huy gui log.");
    return false;
  }
  // Payload JSON gửi lên server
  String payload = String("{\"uid\":\"") + uid +
                   "\",\"device\":\"" + deviceName +
                   "\",\"status\":\"" + status + "\"," +
                   "\"capture\":" + (capture ? "true" : "false") + "}";

  String resp;
  bool ok = postJsonSecureFollowRedirect(scriptUrl, payload, &resp);
  if (ok) {
    Serial.print("Server response: "); Serial.println(resp); // in JSON phản hồi (có thể chứa ImageURL)
  }
  return ok;
}

// ---------- Hành vi khi thẻ HỢP LỆ ----------
void accessGranted(const String& uid) {
  Serial.println("[ACCESS] granted → mo cong");
  digitalWrite(BUZZER_PIN, HIGH);
  digitalWrite(GREEN_LED, HIGH);
  digitalWrite(RELAY_PIN, HIGH);     // giả lập mở cổng (đóng relay)
  sendToSheet(uid, "IN", false);     // gửi log, không cần chụp ảnh
  delay(5000);                       // giữ 5 giây cho dễ quan sát
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(GREEN_LED, LOW);
  digitalWrite(RELAY_PIN, LOW);
}

// ---------- Hành vi khi thẻ KHÔNG HỢP LỆ ----------
void accessDenied(const String& uid) {
  Serial.println("[ACCESS] denied → chup anh (server) & luu");
  digitalWrite(BUZZER_PIN, HIGH);
  digitalWrite(RED_LED, HIGH);
  sendToSheet(uid, "DENIED", true);  // gửi log, yêu cầu server “chụp ảnh” (giả lập) & lưu link
  delay(5000);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(RED_LED, LOW);
}

// ---------- Khởi tạo ----------
void setup() {
  Serial.begin(115200);

  // cấu hình chân xuất
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(GREEN_LED, OUTPUT);
  pinMode(RED_LED, OUTPUT);
  pinMode(RELAY_PIN, OUTPUT);

  // tắt hết ban đầu
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(GREEN_LED, LOW);
  digitalWrite(RED_LED, LOW);
  digitalWrite(RELAY_PIN, LOW);

  // hướng dẫn sử dụng qua Serial
  Serial.println("===== Mo phong kiem tra the RFID (Serial) =====");
  Serial.println("Nhap UID: XX XX XX XX (vi du: 12 34 56 78)");
}

// ---------- Vòng lặp chính ----------
// Đọc UID từ Serial; nếu đúng định dạng thì xét granted/denied
void loop() {
  if (Serial.available()) {
    String input = Serial.readStringUntil('\n');
    input.trim();

    if (!isValidHexUID(input)) {
      Serial.println("UID khong hop le. Nhap: XX XX XX XX (hex), vd: DE AD BE EF");
      return;
    }

    if (isAllowed(input)) accessGranted(input);
    else accessDenied(input);
  }
  delay(10);
}
