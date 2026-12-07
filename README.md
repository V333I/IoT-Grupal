# FloraSense IoT-Grupal — 4ta Entrega (ESP8266 Directo a AWS + Emparejamiento ESP-NOW)

Plataforma IoT de monitoreo multi-invernadero con **conexión directa desde NodeMCU (ESP8266) hacia AWS Cloud — sin Raspberry Pi**, **emparejamiento entre grupos vía ESP-NOW** y **cifrado AES-256-CBC** hacia el backend **NestJS**, **PostgreSQL (Amazon RDS)** y dashboard **Next.js**.

---

## Tabla de Contenidos

1. [Arquitectura General (4ta Entrega)](#arquitectura-general-4ta-entrega)
2. [Telemetría Monitoreada (20 Campos)](#telemetría-monitoreada-20-campos)
3. [Emparejamiento entre Grupos (ESP-NOW ≤ 250 bytes)](#emparejamiento-entre-grupos-esp-now--250-bytes)
4. [Seguridad y Cifrado](#seguridad-y-cifrado)
5. [Estructura del Repositorio](#estructura-del-repositorio)
6. [Configuración del NodeMCU (Firmware 4ta Entrega)](#configuración-del-nodemcu-firmware-4ta-entrega)
7. [Despliegue en AWS EC2 + RDS PostgreSQL](#despliegue-en-aws-ec2--rds-postgresql)
8. [Referencia de API y Vistas Web](#referencia-de-api-y-vistas-web)
9. [Buenas Prácticas de Seguridad](#buenas-prácticas-de-seguridad)

---

## Arquitectura General (4ta Entrega)

En esta entrega se eliminó completamente la Raspberry Pi: la propia **NodeMCU (ESP8266)** actúa como nodo sensor (DHT22 en `D2`) y coordinador directo hacia AWS.

```mermaid
flowchart LR
    subgraph CAMPO["Invernaderos en Campo (Wi-Fi 2.4 GHz + ESP-NOW mismo canal)"]
        N1["NodeMCU Propio (GH-001)<br/>DHT22 (D2/GPIO4) + Métricas ESP8266<br/>Cifrado AES-256-CBC (BearSSL)"]
        N2["NodeMCU Grupo Pareja<br/>DHT22 + Métricas ESP8266"]
    end

    subgraph CLOUD["Servidor Cloud AWS (EC2 + RDS)"]
        API["Backend API NestJS (:3001)<br/>Descifrado AES-256-CBC / RSA-OAEP"]
        DB[("Amazon RDS PostgreSQL 16<br/>Prisma ORM")]
        WEB["Frontend Web Next.js (:3000)<br/>Dashboard 4ta Entrega + /encryption"]
    end

    N1 <-->|"ESP-NOW JSON compacto (<= 250 B)"| N2
    N1 -->|"HTTP POST /api/gateway/sync (AES-256-CBC cada 5 s)"| API
    API <--> DB
    WEB <-->|"REST + JWT"| API
```

---

## Telemetría Monitoreada (20 Campos)

Cada invernadero reporta y visualiza en el dashboard los 20 campos definidos para la 4ta entrega:

| Categoría | Campos |
| :--- | :--- |
| **Identificación del dispositivo** | `node_id`, `mac`, `boot_id`, `firmware` |
| **Sensores ambientales** | `temperature` (°C), `humidity` (%), `status` (`Operativo` / `ERROR`), `last_seen` |
| **Energía y hardware** | `voltage` (V), `current_ma` (mA), `power_mw` (mW), `free_heap` (B / KiB), `heap_fragmentation` (%), `cpu_mhz` (MHz), `uptime` (s) |
| **Red y comunicación** | `sequence`, `channel`, `neighbor_count`, `forwarded_messages`, `rssi` (dBm) |

> Un nodo se considera **En línea** si su última recepción fue hace **≤ 35 segundos**; de lo contrario pasa a **Sin comunicación**.

---

## Emparejamiento entre Grupos (ESP-NOW ≤ 250 bytes)

Como el límite de carga útil de ESP-NOW en ESP8266 es de **250 bytes**, el intercambio directo entre grupos utiliza un **JSON compacto con claves cortas** (~190 bytes) que la NodeMCU traduce automáticamente a los nombres completos de la infografía antes de cifrar y subir ambos invernaderos a AWS:

| Campo infografía | Clave corta ESP-NOW | Campo infografía | Clave corta ESP-NOW |
| :--- | :--- | :--- | :--- |
| `node_id` | `id` | `cpu_mhz` | `cpu` |
| `temperature` | `t` | `uptime` | `up` |
| `humidity` | `h` | `sequence` | `seq` |
| `status` | `s` | `channel` | `ch` |
| `voltage` | `v` | `neighbor_count` | `nb` |
| `current_ma` | `i` | `forwarded_messages` | `fw` |
| `power_mw` | `p` | `rssi` | `rssi` |
| `free_heap` | `fh` | `boot_id` | `b` |
| `heap_fragmentation` | `hf` | `firmware` | `ver` |

- Ambos nodos deben operar en la **misma red Wi-Fi 2.4 GHz** (mismo canal de radio) para que Wi-Fi y ESP-NOW funcionen simultáneamente en el ESP8266.
- El firmware incluye una **cola de recepción ESP-NOW de 4 slots** con filtro anti-ruido y deduplicación por `(sequence, boot_id)`.

---

## Seguridad y Cifrado

- **Cifrado directo ESP8266 → AWS (`AES-256-CBC-PSK`):**
  - El NodeMCU deriva una clave de 256 bits con `SHA-256(GATEWAY_SECRET)` usando **BearSSL**, genera un **IV aleatorio de 16 bytes** por cada transmisión, aplica padding PKCS#7 y cifra el lote JSON con **AES-256-CBC**.
  - Cada petición incluye además la cabecera `x-gateway-key` (`GATEWAY_SECRET`) y queda auditada en la vista `/encryption` del dashboard.
  - El backend también mantiene compatibilidad con sobres híbridos **RSA-OAEP (SHA-256) + AES-256-CBC**.
- **Autenticación web:** JWT (`HS256`) y contraseñas cifradas con `bcrypt`.
- **Control de propiedad:** Los nodos de grupos externos recibidos por ESP-NOW se muestran en modo solo lectura.

---

## Estructura del Repositorio

```text
.
├── .env.example                                            # Plantilla de variables de entorno (sin secretos)
├── .gitignore                                              # Excluye .env, config_wifi.h, llaves privadas y DBs
└── FloraSense-IoT/
    ├── docker-compose.yml                                  # Orquestación de API NestJS y Web Next.js
    ├── apps/
    │   ├── api/                                            # Backend NestJS + Prisma ORM + GatewayService AES/RSA
    │   └── web/                                            # Frontend Next.js (Dashboard 4ta Entrega, /encryption, /history)
    └── firmware/
        └── Coordinador_Cuarta_Entrega/
            ├── Coordinador_Cuarta_Entrega.ino              # Firmware ESP8266 directo a AWS + ESP-NOW
            └── config_wifi.h.example                       # Plantilla segura de configuración Wi-Fi/AWS/MAC
```

---

## Configuración del NodeMCU (Firmware 4ta Entrega)

1. Conecta el sensor **DHT22** al pin **`D2` (`GPIO4`)**, `3V3` y `GND` de tu **NodeMCU 1.0 (ESP-12E Module)**.
2. Entra a `FloraSense-IoT/firmware/Coordinador_Cuarta_Entrega/` y copia la plantilla:
   ```bash
   cp config_wifi.h.example config_wifi.h
   ```
3. Edita `config_wifi.h` (ignorado por Git) con tus valores reales:
   - `WIFI_SSID` y `WIFI_PASS` de tu red **2.4 GHz**.
   - `PEER_MAC_COMPANERO` con la MAC del nodo del otro grupo.
   - `AWS_SYNC_URL` (`http://TU_IP_EC2:3001/api/gateway/sync`) y `GATEWAY_SECRET`.
   - `MI_NODE_ID` (por ejemplo `"GH-001"`).
4. En **Arduino IDE**, instala la librería **DHT sensor library (Adafruit)**, selecciona **NodeMCU 1.0 (ESP-12E Module)**, sube `Coordinador_Cuarta_Entrega.ino` y verifica en el Monitor Serie (`115200` baud) las líneas `[WiFi OK]`, `[ESP-NOW OK]` y `[AWS DIRECTO] HTTP 201`.

---

## Despliegue en AWS EC2 + RDS PostgreSQL

1. Clona el repositorio en la instancia EC2 en la rama `eva4` y crea el archivo `.env` a partir de `.env.example` configurando `DATABASE_URL` (Amazon RDS), `JWT_SECRET`, `GATEWAY_SECRET` y `NEXT_PUBLIC_API_URL`.
2. Levanta los contenedores de API y Web:
   ```bash
   docker compose up -d --build api web
   ```
   El contenedor `api` ejecuta automáticamente `prisma generate` y `prisma db push` al iniciar para sincronizar los 20 campos de telemetría en Amazon RDS.
3. Abre los puertos `3000` (Web) y `3001` (API) en el Security Group de EC2.

---

## Referencia de API y Vistas Web

### Endpoints principales (Backend `:3001`)
| Método | Ruta | Autenticación | Descripción |
| :--- | :--- | :--- | :--- |
| `POST` | `/api/auth/login` | Pública | Inicio de sesión y emisión de JWT |
| `GET` | `/api/devices/overview` | Bearer JWT | Estado en tiempo real y los 20 campos de cada invernadero |
| `GET` | `/api/gateway/status` | Pública | Estado de sincronización y contador de paquetes cifrados |
| `GET` | `/api/gateway/packets` | Bearer JWT | Auditoría de paquetes cifrados recibidos (`/encryption`) |
| `POST` | `/api/gateway/sync` | `x-gateway-key` | Recibe telemetría cifrada (`AES-256-CBC-PSK` o `RSA+AES`) desde el ESP8266 |

### Vistas Web (Frontend `:3000`)
- `/` — Dashboard de la 4ta entrega (resumen general, buscador, filtro de estado y tarjetas con los 20 indicadores por invernadero)
- `/encryption` — Monitor en vivo de paquetes cifrados `AES-256-CBC`
- `/history` — Historial de lecturas por invernadero
- `/mesh` — Utilidad de claves y MACs ESP8266
- `/rules` y `/policies` — Reglas y políticas de seguridad IoT

---

## Buenas Prácticas de Seguridad

- **Nunca subas a Git:** `.env`, `config_wifi.h`, `arduino_local_keys/`, llaves privadas (`*.pem`, `*.key`) ni bases de datos locales.
- **Rotación de secretos:** Utiliza un `GATEWAY_SECRET` y `JWT_SECRET` largos y aleatorios en producción.
- **Protección en tránsito:** Para entornos productivos públicos se recomienda habilitar TLS/HTTPS mediante un proxy inverso (Nginx/Caddy) frente a los puertos `3000` y `3001`.
