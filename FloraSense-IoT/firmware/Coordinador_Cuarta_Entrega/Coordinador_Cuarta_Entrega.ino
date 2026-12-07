#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <espnow.h>
#include <user_interface.h>
#include <bearssl/bearssl.h>
#include <DHT.h>

#include "config_wifi.h"

#if USAR_ADC_VCC
ADC_MODE(ADC_VCC);
#endif

// ============================================================================
// PINES DEL SENSOR (DHT22 en D2 / GPIO4)
// ============================================================================
#define DHT_PIN   4     // Pin D2 (GPIO4) -> Sensor DHT22
#define DHTTYPE   DHT22

DHT dht(DHT_PIN, DHTTYPE);

// ============================================================================
// ESTRUCTURA INTERNA DE TELEMETRIA (20 campos de la infografia 4ta Entrega)
// ============================================================================
#define MAGIC_V4_0 0x56  // 'V'
#define MAGIC_V4_1 0x34  // '4'

// IMPORTANTE: SIN __attribute__((packed)) para mantener alineacion de 4 bytes en Xtensa ESP8266
// (evita Exception 9 LoadStoreAlignmentCause al pasar &out->temperature / &out->voltage)
struct TelemetriaV4EspNow {
  uint8_t  magic[2];          // 'V','4'
  char     node_id[20];       // Ej: "GH-001" o "INVERNADERO_1"
  char     name[28];          // Ej: "Invernadero 1"
  char     boot_id[20];       // Identificador de arranque
  char     firmware[24];      // Version firmware
  char     status[20];        // "Operativo", "OK", etc.
  uint8_t  mac[6];            // MAC del nodo emisor
  uint8_t  tiene_temp;        // 1 = temperature/humidity validas, 0 = null
  float    temperature;       // C
  float    humidity;          // %
  float    voltage;           // V
  float    current_ma;        // mA
  float    power_mw;          // mW
  uint32_t free_heap;         // bytes
  uint8_t  heap_fragmentation;// %
  uint8_t  cpu_mhz;           // MHz
  uint32_t uptime;            // segundos
  uint32_t sequence;          // secuencia de mensaje
  uint8_t  channel;           // canal Wi-Fi
  uint8_t  neighbor_count;    // vecinos conocidos
  uint32_t forwarded_messages;// mensajes reenviados
  int16_t  rssi;              // dBm
};

// ============================================================================
// ESTADO LOCAL Y COLA DE RECEPCION ESP-NOW (anti-perdida con ruido de sala)
// ============================================================================
#define MAX_VECINOS 4
#define MAX_ESPNOW_RAW 250
#define RX_QUEUE_SIZE 4

struct RegistroVecino {
  bool activo;
  unsigned long ultimoRxMs;
  uint8_t mac[6];
  TelemetriaV4EspNow data;
};

struct RxItem {
  uint8_t mac[6];
  uint8_t len;
  uint8_t datos[MAX_ESPNOW_RAW + 1];
};

static RegistroVecino vecinos[MAX_VECINOS];
static RxItem colaRx[RX_QUEUE_SIZE];
static volatile uint8_t colaHead = 0;
static volatile uint8_t colaTail = 0;

uint8_t miMAC[6];
char miMacStr[18];
char miBootId[20];
uint32_t secuenciaEnvio = 1;
uint32_t mensajesReenviados = 0;
uint8_t canalAnterior = 0;

float ultimaTempValida = NAN;
float ultimaHumValida = NAN;
bool dhtOperativo = false;

static const uint8_t BROADCAST_MAC[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static const uint8_t COMPANERO_MAC[6] = PEER_MAC_COMPANERO;
static const unsigned long INTERVALO_ENVIO_MS = 5000;
static unsigned long ultimoEnvioMs = 0;

// Buffers estaticos para evitar desbordamiento de stack en ESP8266
static char espNowTxBuf[252];
static char jsonPlainBuf[2048];
static uint8_t aesBuf[2064];
static char hexPayloadBuf[4140];
static char httpBodyBuf[4300];

static void bytesAHex(const uint8_t* src, size_t len, char* dst) {
  static const char HEX_CHARS[] = "0123456789abcdef";
  for (size_t i = 0; i < len; i++) {
    dst[i * 2]     = HEX_CHARS[(src[i] >> 4) & 0x0F];
    dst[i * 2 + 1] = HEX_CHARS[src[i] & 0x0F];
  }
  dst[len * 2] = '\0';
}

static void formatearMac(const uint8_t* mac, char* out) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static uint8_t contarVecinosActivos() {
  uint8_t n = 0;
  unsigned long ahora = millis();
  for (int i = 0; i < MAX_VECINOS; i++) {
    if (vecinos[i].activo && (ahora - vecinos[i].ultimoRxMs <= 60000UL)) {
      n++;
    }
  }
  return n;
}

static int buscarOSepararSlotVecino(const uint8_t* mac) {
  for (int i = 0; i < MAX_VECINOS; i++) {
    if (vecinos[i].activo && memcmp(vecinos[i].mac, mac, 6) == 0) {
      return i;
    }
  }
  for (int i = 0; i < MAX_VECINOS; i++) {
    if (!vecinos[i].activo) {
      return i;
    }
  }
  return 0;
}

// ============================================================================
// PARSER JSON COMPACTO (traduce claves cortas y largas del companero)
// Claves cortas soportadas:
// id, t, h, s, v, i, p, fh, hf, cpu, up, seq, ch, nb, fw, rssi, b, ver
// ============================================================================
static const char* buscarValorJson(const char* json, const char* key) {
  char patron[28];
  snprintf(patron, sizeof(patron), "\"%s\"", key);
  size_t patLen = strlen(patron);

  const char* p = json;
  while ((p = strstr(p, patron)) != NULL) {
    const char* q = p + patLen;
    while (*q == ' ' || *q == '\t') q++;
    if (*q == ':') {
      q++;
      while (*q == ' ' || *q == '\t') q++;
      return q;
    }
    p += patLen;
  }
  return NULL;
}

static bool extraerJsonString(const char* json, const char* key1, const char* key2, char* out, size_t outSize) {
  const char* val = buscarValorJson(json, key1);
  if (!val && key2) val = buscarValorJson(json, key2);
  if (!val || *val != '"') return false;
  val++;
  size_t idx = 0;
  while (*val && *val != '"' && idx + 1 < outSize) {
    if (*val == '\\' && *(val + 1)) {
      val++;
    }
    char c = *val++;
    if (c == '"' || c == '\\' || c < 0x20) continue;
    out[idx++] = c;
  }
  out[idx] = '\0';
  return idx > 0;
}

static bool extraerJsonFloat(const char* json, const char* key1, const char* key2, float* out) {
  const char* val = buscarValorJson(json, key1);
  if (!val && key2) val = buscarValorJson(json, key2);
  if (!val) return false;
  char* endPtr = NULL;
  float v = strtof(val, &endPtr);
  if (endPtr == val || isnan(v) || isinf(v)) return false;
  *out = v;
  return true;
}

static bool extraerJsonUint(const char* json, const char* key1, const char* key2, uint32_t* out) {
  const char* val = buscarValorJson(json, key1);
  if (!val && key2) val = buscarValorJson(json, key2);
  if (!val) return false;
  if (*val == '-') return false;
  char* endPtr = NULL;
  unsigned long v = strtoul(val, &endPtr, 10);
  if (endPtr == val) return false;
  *out = (uint32_t)v;
  return true;
}

static bool extraerJsonInt(const char* json, const char* key1, const char* key2, int32_t* out) {
  const char* val = buscarValorJson(json, key1);
  if (!val && key2) val = buscarValorJson(json, key2);
  if (!val) return false;
  char* endPtr = NULL;
  long v = strtol(val, &endPtr, 10);
  if (endPtr == val) return false;
  *out = (int32_t)v;
  return true;
}

static bool parsearJsonVecino(const char* json, const uint8_t* macOrigen, TelemetriaV4EspNow* out) {
  memset(out, 0, sizeof(TelemetriaV4EspNow));
  out->magic[0] = MAGIC_V4_0;
  out->magic[1] = MAGIC_V4_1;
  memcpy(out->mac, macOrigen, 6);

  snprintf(out->node_id, sizeof(out->node_id), "GH-%02X%02X", macOrigen[4], macOrigen[5]);
  strncpy(out->status, "Operativo", sizeof(out->status) - 1);
  strncpy(out->firmware, "esp8266-peer", sizeof(out->firmware) - 1);
  snprintf(out->boot_id, sizeof(out->boot_id), "PEER-%02X%02X", macOrigen[4], macOrigen[5]);
  out->voltage = 3.30f;
  out->cpu_mhz = 80;
  out->channel = (uint8_t)WiFi.channel();
  out->rssi = (WiFi.status() == WL_CONNECTED) ? (int16_t)WiFi.RSSI() : -70;

  bool tieneId = extraerJsonString(json, "id", "node_id", out->node_id, sizeof(out->node_id));
  if (!extraerJsonString(json, "name", NULL, out->name, sizeof(out->name))) {
    snprintf(out->name, sizeof(out->name), "Invernadero (%s)", out->node_id);
  }
  extraerJsonString(json, "s", "status", out->status, sizeof(out->status));
  extraerJsonString(json, "b", "boot_id", out->boot_id, sizeof(out->boot_id));
  extraerJsonString(json, "ver", "firmware", out->firmware, sizeof(out->firmware));

  bool tieneTemp = extraerJsonFloat(json, "t", "temperature", &out->temperature);
  bool tieneHum  = extraerJsonFloat(json, "h", "humidity", &out->humidity);
  out->tiene_temp = (tieneTemp || tieneHum) ? 1 : 0;

  extraerJsonFloat(json, "v", "voltage", &out->voltage);
  extraerJsonFloat(json, "i", "current_ma", &out->current_ma);
  if (!extraerJsonFloat(json, "p", "power_mw", &out->power_mw)) {
    out->power_mw = out->voltage * out->current_ma;
  }

  uint32_t uVal = 0;
  bool tieneSeq = false;
  if (extraerJsonUint(json, "fh", "free_heap", &uVal)) out->free_heap = uVal;
  if (extraerJsonUint(json, "hf", "heap_fragmentation", &uVal)) out->heap_fragmentation = (uint8_t)uVal;
  if (extraerJsonUint(json, "cpu", "cpu_mhz", &uVal)) out->cpu_mhz = (uint8_t)uVal;
  if (extraerJsonUint(json, "up", "uptime", &uVal)) out->uptime = uVal;
  if (extraerJsonUint(json, "seq", "sequence", &uVal)) { out->sequence = uVal; tieneSeq = true; }
  if (extraerJsonUint(json, "ch", "channel", &uVal)) out->channel = (uint8_t)uVal;
  if (extraerJsonUint(json, "nb", "neighbor_count", &uVal)) out->neighbor_count = (uint8_t)uVal;
  if (extraerJsonUint(json, "fw", "forwarded_messages", &uVal)) out->forwarded_messages = uVal;

  int32_t iVal = 0;
  if (extraerJsonInt(json, "rssi", NULL, &iVal)) out->rssi = (int16_t)iVal;

  // Aceptar incluso si el DHT22 de la pareja falla temporalmente (su codigo omite t y h si falla)
  return (tieneId || tieneSeq || tieneTemp || tieneHum);
}

void alRecibirEspNow(uint8_t* macOrigen, uint8_t* datos, uint8_t len) {
  if (len == 0 || len > MAX_ESPNOW_RAW) return;
  if (memcmp(macOrigen, miMAC, 6) == 0) return;

  // Ignorar ruido de otros grupos en el salon: solo encolar si es nuestro companero o empieza por '{'
  bool esCompanero = (memcmp(macOrigen, COMPANERO_MAC, 6) == 0);
  if (!esCompanero && datos[0] != '{') return;

  uint8_t siguiente = (colaHead + 1) % RX_QUEUE_SIZE;
  if (siguiente == colaTail) return; // cola llena

  memcpy(colaRx[colaHead].mac, macOrigen, 6);
  memcpy(colaRx[colaHead].datos, datos, len);
  colaRx[colaHead].datos[len] = '\0';
  colaRx[colaHead].len = len;
  colaHead = siguiente;
}

void procesarColaVecinos() {
  while (colaTail != colaHead) {
    static RxItem item;
    item = colaRx[colaTail];
    colaTail = (colaTail + 1) % RX_QUEUE_SIZE;

    char macStr[18];
    formatearMac(item.mac, macStr);

    int startIdx = 0;
    while (startIdx < item.len && (item.datos[startIdx] == ' ' || item.datos[startIdx] == '\r' || item.datos[startIdx] == '\n' || item.datos[startIdx] == '\t')) {
      startIdx++;
    }
    int endIdx = item.len - 1;
    while (endIdx > startIdx && (item.datos[endIdx] == ' ' || item.datos[endIdx] == '\r' || item.datos[endIdx] == '\n' || item.datos[endIdx] == '\t' || item.datos[endIdx] == '\0')) {
      endIdx--;
    }

    if (startIdx < endIdx && item.datos[startIdx] == '{' && item.datos[endIdx] == '}') {
      item.datos[endIdx + 1] = '\0';
      TelemetriaV4EspNow pkt;
      if (parsearJsonVecino((const char*)(item.datos + startIdx), item.mac, &pkt)) {
        int slot = buscarOSepararSlotVecino(item.mac);
        bool esDuplicado = (vecinos[slot].activo &&
                            pkt.sequence != 0 &&
                            vecinos[slot].data.sequence == pkt.sequence &&
                            strcmp(vecinos[slot].data.boot_id, pkt.boot_id) == 0);
        vecinos[slot].activo = true;
        vecinos[slot].ultimoRxMs = millis();
        memcpy(vecinos[slot].mac, item.mac, 6);
        vecinos[slot].data = pkt;
        if (!esDuplicado) {
          mensajesReenviados++;
        }

        Serial.printf("[ESP-NOW RX JSON OK] %s (%s) | T=%.1fC H=%.1f%% V=%.2fV seq=%u rssi=%d\n",
                      pkt.node_id, macStr, pkt.temperature, pkt.humidity,
                      pkt.voltage, pkt.sequence, pkt.rssi);
      } else {
        Serial.printf("[ESP-NOW RX JSON INVALIDO] Desde %s: %s\n", macStr, (const char*)(item.datos + startIdx));
      }
    } else if (memcmp(item.mac, COMPANERO_MAC, 6) == 0) {
      Serial.printf("[ESP-NOW RX COMPANERO-NO-JSON] %s | len=%u B (revisa ESPNOW_JSON_PLANO=1)\n",
                    macStr, item.len);
    }
  }
}

static float leerVoltajeV() {
#if USAR_ADC_VCC
  return ESP.getVcc() / 1000.0f;
#else
  return 3.30f;
#endif
}

static float estimarCorrienteMa(int rssiDbm) {
  float extraTx = (rssiDbm < -75) ? 4.5f : ((rssiDbm < -65) ? 2.2f : 0.8f);
  return 80.5f + extraTx;
}

static void construirTelemetriaPropia(TelemetriaV4EspNow* out, int rssiDbm) {
  float h = dht.readHumidity();
  float t = dht.readTemperature();
  if (!isnan(h) && !isnan(t)) {
    ultimaHumValida = h;
    ultimaTempValida = t;
    dhtOperativo = true;
  } else {
    dhtOperativo = false;
    Serial.println("[DHT22] Aviso: sin lectura en D2 (GPIO4).");
  }

  memset(out, 0, sizeof(TelemetriaV4EspNow));
  out->magic[0] = MAGIC_V4_0;
  out->magic[1] = MAGIC_V4_1;
  strncpy(out->node_id, MI_NODE_ID, sizeof(out->node_id) - 1);
  strncpy(out->name, MI_NODE_NAME, sizeof(out->name) - 1);
  strncpy(out->boot_id, miBootId, sizeof(out->boot_id) - 1);
  strncpy(out->firmware, FIRMWARE_VERSION, sizeof(out->firmware) - 1);
  strncpy(out->status, dhtOperativo ? "Operativo" : "Sin lectura DHT22", sizeof(out->status) - 1);
  memcpy(out->mac, miMAC, 6);

  out->tiene_temp  = isnan(ultimaTempValida) ? 0 : 1;
  out->temperature = isnan(ultimaTempValida) ? 0.0f : ultimaTempValida;
  out->humidity    = isnan(ultimaHumValida) ? 0.0f : ultimaHumValida;
  out->voltage     = leerVoltajeV();
  out->current_ma  = estimarCorrienteMa(rssiDbm);
  out->power_mw    = out->voltage * out->current_ma;
  out->free_heap   = ESP.getFreeHeap();
  out->heap_fragmentation = ESP.getHeapFragmentation();
  out->cpu_mhz     = (uint8_t)ESP.getCpuFreqMHz();
  out->uptime      = millis() / 1000UL;
  out->sequence    = secuenciaEnvio++;
  out->channel     = (uint8_t)WiFi.channel();
  out->neighbor_count = contarVecinosActivos();
  out->forwarded_messages = mensajesReenviados;
  out->rssi        = (int16_t)rssiDbm;
}

static void enviarEspNowJsonCorto(const TelemetriaV4EspNow& propio) {
  int txLen = snprintf(
    espNowTxBuf, sizeof(espNowTxBuf),
    "{\"id\":\"%s\",\"t\":%.1f,\"h\":%.1f,\"s\":\"%s\",\"v\":%.2f,\"i\":%.1f,\"p\":%.1f,"
    "\"fh\":%u,\"hf\":%u,\"cpu\":%u,\"up\":%u,\"seq\":%u,\"ch\":%u,\"nb\":%u,\"fw\":%u,"
    "\"rssi\":%d,\"b\":\"%s\",\"ver\":\"%s\"}",
    propio.node_id, propio.temperature, propio.humidity,
    dhtOperativo ? "OK" : "ERR",
    propio.voltage, propio.current_ma, propio.power_mw,
    propio.free_heap, propio.heap_fragmentation, propio.cpu_mhz, propio.uptime,
    propio.sequence, propio.channel, propio.neighbor_count, propio.forwarded_messages,
    propio.rssi, propio.boot_id, propio.firmware
  );

  if (txLen <= 0 || txLen > 250) {
    Serial.printf("[ESP-NOW TX] Error: JSON excede 250 B (len=%d)\n", txLen);
    return;
  }

  esp_now_send((uint8_t*)COMPANERO_MAC, (uint8_t*)espNowTxBuf, (uint8_t)txLen);
  yield();
}

static int anexarNodoJson(char* dst, size_t maxLen, size_t pos, const TelemetriaV4EspNow& n) {
  char macStr[18];
  formatearMac(n.mac, macStr);

  char tempStr[16], humStr[16];
  if (!n.tiene_temp) {
    strcpy(tempStr, "null");
    strcpy(humStr, "null");
  } else {
    snprintf(tempStr, sizeof(tempStr), "%.1f", n.temperature);
    snprintf(humStr, sizeof(humStr), "%.1f", n.humidity);
  }

  int written = snprintf(
    dst + pos,
    maxLen - pos,
    "{\"node_id\":\"%s\",\"name\":\"%s\",\"mac\":\"%s\",\"boot_id\":\"%s\",\"firmware\":\"%s\","
    "\"temperature\":%s,\"humidity\":%s,\"status\":\"%s\","
    "\"voltage\":%.2f,\"current_ma\":%.1f,\"power_mw\":%.1f,"
    "\"free_heap\":%u,\"heap_fragmentation\":%u,\"cpu_mhz\":%u,\"uptime\":%u,"
    "\"sequence\":%u,\"channel\":%u,\"neighbor_count\":%u,\"forwarded_messages\":%u,\"rssi\":%d}",
    n.node_id, n.name, macStr, n.boot_id, n.firmware,
    tempStr, humStr, n.status,
    n.voltage, n.current_ma, n.power_mw,
    n.free_heap, n.heap_fragmentation, n.cpu_mhz, n.uptime,
    n.sequence, n.channel, n.neighbor_count, n.forwarded_messages, (int)n.rssi
  );
  if (written < 0 || pos + (size_t)written >= maxLen) return -1;
  return (int)(pos + (size_t)written);
}

static bool enviarDirectoAAws(const TelemetriaV4EspNow& propio) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[WiFi] Desconectado, reintentando conexion...");
    return false;
  }

  size_t pos = 0;
  int n = snprintf(jsonPlainBuf, sizeof(jsonPlainBuf),
                   "{\"gatewayId\":\"esp8266-%s\",\"nodes\":[", MI_NODE_ID);
  if (n < 0) return false;
  pos = (size_t)n;

  int nextPos = anexarNodoJson(jsonPlainBuf, sizeof(jsonPlainBuf), pos, propio);
  if (nextPos < 0) return false;
  pos = (size_t)nextPos;

  unsigned long ahora = millis();
  for (int i = 0; i < MAX_VECINOS; i++) {
    if (vecinos[i].activo && (ahora - vecinos[i].ultimoRxMs <= 35000UL)) {
      if (pos + 2 >= sizeof(jsonPlainBuf)) break;
      jsonPlainBuf[pos++] = ',';
      int vPos = anexarNodoJson(jsonPlainBuf, sizeof(jsonPlainBuf), pos, vecinos[i].data);
      if (vPos < 0) {
        pos--;
        break;
      }
      pos = (size_t)vPos;
    }
  }

  if (pos + 3 >= sizeof(jsonPlainBuf)) return false;
  jsonPlainBuf[pos++] = ']';
  jsonPlainBuf[pos++] = '}';
  jsonPlainBuf[pos]   = '\0';

  const char* bodyAEnviar = jsonPlainBuf;

#if USAR_CIFRADO_AWS
  uint8_t aesKey[32];
  static br_sha256_context shaCtx;
  br_sha256_init(&shaCtx);
  br_sha256_update(&shaCtx, GATEWAY_SECRET, strlen(GATEWAY_SECRET));
  br_sha256_out(&shaCtx, aesKey);

  uint8_t iv[16];
  for (int i = 0; i < 16; i += 4) {
    uint32_t r = RANDOM_REG32;
    memcpy(iv + i, &r, 4);
  }

  size_t pad = 16 - (pos % 16);
  size_t paddedLen = pos + pad;
  if (paddedLen > sizeof(aesBuf)) return false;
  memcpy(aesBuf, jsonPlainBuf, pos);
  memset(aesBuf + pos, (uint8_t)pad, pad);

  static br_aes_big_cbcenc_keys aesCtx;
  br_aes_big_cbcenc_init(&aesCtx, aesKey, 32);
  uint8_t ivCopia[16];
  memcpy(ivCopia, iv, 16);
  br_aes_big_cbcenc_run(&aesCtx, ivCopia, aesBuf, paddedLen);

  char ivHex[33];
  bytesAHex(iv, 16, ivHex);
  bytesAHex(aesBuf, paddedLen, hexPayloadBuf);

  snprintf(httpBodyBuf, sizeof(httpBodyBuf),
           "{\"mode\":\"AES-256-CBC-PSK\",\"encoding\":\"hex\",\"iv\":\"%s\",\"payload\":\"%s\"}",
           ivHex, hexPayloadBuf);
  bodyAEnviar = httpBodyBuf;
#endif

  WiFiClient client;
  client.setNoDelay(true);
  client.setTimeout(10000);
  HTTPClient http;
  http.setReuse(false);
  http.useHTTP10(true);
  http.setTimeout(10000);
  if (!http.begin(client, AWS_SYNC_URL)) {
    Serial.println("[AWS] Error inicializando HTTPClient.");
    return false;
  }

  http.addHeader("Content-Type", "application/json");
  http.addHeader("x-gateway-key", GATEWAY_SECRET);

  int code = http.POST((uint8_t*)bodyAEnviar, strlen(bodyAEnviar));
  if (code > 0) {
    Serial.printf("[AWS DIRECTO] HTTP %d | T=%.1fC H=%.1f%% | seq=%u | heap=%u B | RSSI=%d dBm | ch=%d | vecinos=%u\n",
                  code, propio.temperature, propio.humidity, propio.sequence, propio.free_heap,
                  (int)propio.rssi, WiFi.channel(), propio.neighbor_count);
  } else {
    Serial.printf("[AWS DIRECTO] Error HTTP: %s\n", http.errorToString(code).c_str());
  }
  http.end();
  return (code >= 200 && code < 300);
}

void registrarPeersEspNow() {
  esp_now_del_peer((uint8_t*)COMPANERO_MAC);
  esp_now_del_peer((uint8_t*)BROADCAST_MAC);
  // Canal 0 = canal actual del Wi-Fi (identico al firmware de tu companera)
  esp_now_add_peer((uint8_t*)COMPANERO_MAC, ESP_NOW_ROLE_COMBO, 0, NULL, 0);
  esp_now_add_peer((uint8_t*)BROADCAST_MAC, ESP_NOW_ROLE_COMBO, 0, NULL, 0);
}

void asegurarWifi() {
  if (WiFi.status() == WL_CONNECTED) return;

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("\n[WiFi] Conectando a %s", WIFI_SSID);
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - inicio < 15000UL)) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[WiFi OK] IP=%s | Canal=%u | RSSI=%d dBm\n",
                  WiFi.localIP().toString().c_str(), (unsigned)WiFi.channel(), WiFi.RSSI());
  } else {
    Serial.println("[WiFi] No conecto aun; reintentando en proximo ciclo.");
  }
}

void setup() {
  Serial.begin(115200);
  delay(350);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.macAddress(miMAC);
  formatearMac(miMAC, miMacStr);
  snprintf(miBootId, sizeof(miBootId), "B-%06X-%04X",
           ESP.getChipId(), (uint16_t)(RANDOM_REG32 & 0xFFFF));

  dht.begin();
  asegurarWifi();

  if (esp_now_init() == 0) {
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_recv_cb(alRecibirEspNow);
    registrarPeersEspNow();
    canalAnterior = (uint8_t)WiFi.channel();

    char compMacStr[18];
    formatearMac(COMPANERO_MAC, compMacStr);
    Serial.printf("[ESP-NOW OK] Canal=%u | Mi MAC=%s | Peer=%s | BootID=%s\n",
                  canalAnterior, miMacStr, compMacStr, miBootId);
  } else {
    Serial.println("[ESP-NOW] Error inicializando ESP-NOW.");
  }
}

void loop() {
  procesarColaVecinos();

  if (millis() - ultimoEnvioMs >= INTERVALO_ENVIO_MS) {
    ultimoEnvioMs = millis();

    asegurarWifi();
    if (WiFi.status() == WL_CONNECTED && WiFi.channel() != canalAnterior) {
      canalAnterior = (uint8_t)WiFi.channel();
      registrarPeersEspNow();
    }

    int rssi = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : -100;
    static TelemetriaV4EspNow propio;
    construirTelemetriaPropia(&propio, rssi);

    // 1. Enviar directo a AWS EC2 primero
    enviarDirectoAAws(propio);
    delay(40);

    // 2. Enviar JSON corto (<= 250 B) por ESP-NOW directo a PEER_MAC_COMPANERO
    enviarEspNowJsonCorto(propio);
  }
  delay(5);
}
