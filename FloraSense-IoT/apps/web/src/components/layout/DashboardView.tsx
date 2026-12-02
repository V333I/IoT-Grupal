"use client";
import { apiFetch } from '../../lib/api';

import React, { useCallback, useEffect, useMemo, useState } from 'react';
import Link from 'next/link';
import { RefreshCw, ShieldCheck } from 'lucide-react';
import { Sidebar } from './Sidebar';
import { LoginView } from './LoginView';

const safeGetItem = (k: string) => {
  try {
    return typeof window !== 'undefined' ? window.localStorage.getItem(k) : null;
  } catch {
    return null;
  }
};
const safeSetItem = (k: string, v: string) => {
  try {
    if (typeof window !== 'undefined') window.localStorage.setItem(k, v);
  } catch {}
};

type DeviceTelemetry = {
  temperatureC: number | null;
  airHumidityPct: number | null;
  soilMoisturePct: number | null;
  pumpOn: boolean;
  fanOn: boolean;
  rssi: number | null;
  voltage: number | null;
  currentMa: number | null;
  powerMw: number | null;
  freeHeap: number | null;
  heapFragmentation: number | null;
  cpuMhz: number | null;
  uptimeSec: number | null;
  sequence: number | null;
  wifiChannel: number | null;
  neighborCount: number | null;
  forwardedMessages: number | null;
  sensorStatus: string | null;
  bootId: string | null;
  timestamp: string;
};

type DeviceOverview = {
  id: string;
  deviceKey: string;
  name: string;
  locationLabel?: string | null;
  description?: string | null;
  mac?: string | null;
  firmwareVersion?: string | null;
  bootId?: string | null;
  sensorStatus?: string | null;
  status: 'ONLINE' | 'OFFLINE' | 'UNKNOWN';
  mode: 'AUTO' | 'MANUAL';
  canControl?: boolean;
  lastSeenAt: string | null;
  pendingCommands: number;
  lastTelemetry: DeviceTelemetry | null;
};

type GatewayStatus = {
  connected: boolean;
  gatewayId: string | null;
  lastSyncAt: string | null;
  totalEncryptedSyncs: number;
  lastNodesCount: number;
  encryption: string;
};

const formatDecimalCL = (val: number | null | undefined, decimals = 1): string | null => {
  if (val === null || val === undefined || Number.isNaN(val)) return null;
  return val.toFixed(decimals).replace('.', ',');
};

const formatUptime = (sec: number | null | undefined): string => {
  if (sec === null || sec === undefined || Number.isNaN(sec) || sec < 0) return '—';
  const total = Math.floor(sec);
  const days = Math.floor(total / 86400);
  const hours = Math.floor((total % 86400) / 3600);
  const mins = Math.floor((total % 3600) / 60);
  return `${days}d ${String(hours).padStart(2, '0')}h ${String(mins).padStart(2, '0')}m`;
};

const formatChileTime = (date: Date): string => {
  try {
    return new Intl.DateTimeFormat('es-CL', {
      timeZone: 'America/Santiago',
      hour: '2-digit',
      minute: '2-digit',
      second: '2-digit',
      hour12: false,
    }).format(date);
  } catch {
    return date.toTimeString().slice(0, 8);
  }
};

const formatChileDateTime = (iso?: string | null): string => {
  if (!iso) return '—';
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return '—';
  try {
    const parts = new Intl.DateTimeFormat('es-CL', {
      timeZone: 'America/Santiago',
      day: '2-digit',
      month: '2-digit',
      year: 'numeric',
      hour: '2-digit',
      minute: '2-digit',
      second: '2-digit',
      hour12: false,
    }).formatToParts(d);
    const get = (t: string) => parts.find((p) => p.type === t)?.value || '00';
    return `${get('day')}/${get('month')}/${get('year')} ${get('hour')}:${get('minute')}:${get('second')}`;
  } catch {
    return d.toLocaleString('es-CL');
  }
};

const formatAgeShort = (iso?: string | null, nowMs?: number): { label: string; seconds: number | null } => {
  if (!iso) return { label: '—', seconds: null };
  const ts = new Date(iso).getTime();
  if (Number.isNaN(ts)) return { label: '—', seconds: null };
  const diffSec = Math.max(0, Math.floor(((nowMs ?? Date.now()) - ts) / 1000));
  if (diffSec < 120) return { label: `${diffSec} s`, seconds: diffSec };
  const mins = Math.floor(diffSec / 60);
  if (mins < 120) return { label: `${mins} min`, seconds: diffSec };
  const hours = Math.floor(mins / 60);
  return { label: `${hours} h`, seconds: diffSec };
};

export function DashboardView() {
  const [isAuthenticated, setIsAuthenticated] = useState<boolean | null>(null);
  const [devices, setDevices] = useState<DeviceOverview[]>([]);
  const [gatewayStatus, setGatewayStatus] = useState<GatewayStatus | null>(null);
  const [loading, setLoading] = useState(true);
  const [refreshing, setRefreshing] = useState(false);
  const [lastUpdated, setLastUpdated] = useState<Date>(() => new Date());
  const [nowMs, setNowMs] = useState<number>(() => Date.now());
  const [search, setSearch] = useState('');
  const [statusFilter, setStatusFilter] = useState<'all' | 'online' | 'offline'>('all');

  useEffect(() => {
    const isAuth = safeGetItem('fs_auth_token') === 'true';
    setIsAuthenticated(isAuth);
    try {
      const savedSearch = window.sessionStorage.getItem('ghSearch') || '';
      const savedFilter = (window.sessionStorage.getItem('ghFilter') as 'all' | 'online' | 'offline') || 'all';
      setSearch(savedSearch);
      setStatusFilter(savedFilter);
    } catch {}
  }, []);

  const handleLogin = () => {
    safeSetItem('fs_auth_token', 'true');
    setIsAuthenticated(true);
  };

  const fetchOverview = useCallback(async (manual = false) => {
    if (!isAuthenticated) return;
    if (manual) setRefreshing(true);
    try {
      const [overviewRes, gwRes] = await Promise.all([
        apiFetch(`/api/devices/overview?_t=${Date.now()}`),
        apiFetch(`/api/gateway/status?_t=${Date.now()}`),
      ]);

      if (overviewRes.ok) {
        const list: DeviceOverview[] = await overviewRes.json();
        setDevices(list);
        setLastUpdated(new Date());
      }
      if (gwRes.ok) {
        setGatewayStatus(await gwRes.json());
      }
    } catch (e) {
      console.error(e);
    } finally {
      setLoading(false);
      if (manual) setRefreshing(false);
    }
  }, [isAuthenticated]);

  useEffect(() => {
    if (!isAuthenticated) return;
    fetchOverview();
    const poll = setInterval(() => fetchOverview(false), 3000);
    const clock = setInterval(() => setNowMs(Date.now()), 1000);
    return () => {
      clearInterval(poll);
      clearInterval(clock);
    };
  }, [isAuthenticated, fetchOverview]);

  const handleSearchChange = (value: string) => {
    setSearch(value);
    try {
      window.sessionStorage.setItem('ghSearch', value);
    } catch {}
  };

  const handleFilterChange = (value: 'all' | 'online' | 'offline') => {
    setStatusFilter(value);
    try {
      window.sessionStorage.setItem('ghFilter', value);
    } catch {}
  };

  const enrichedNodes = useMemo(() => {
    return devices
      .filter((dev) => dev.lastTelemetry !== null)
      .map((dev) => {
        const tel = dev.lastTelemetry!;
        const age = formatAgeShort(tel.timestamp || dev.lastSeenAt, nowMs);
        const isOnline = age.seconds !== null ? age.seconds <= 35 : dev.status === 'ONLINE';
        return { dev, tel, age, isOnline };
      });
  }, [devices, nowMs]);

  const onlineCount = useMemo(
    () => enrichedNodes.filter((n) => n.isOnline).length,
    [enrichedNodes],
  );
  const offlineCount = enrichedNodes.length - onlineCount;

  const filteredNodes = useMemo(() => {
    const q = search.toLowerCase().trim();
    return enrichedNodes.filter(({ dev, isOnline }) => {
      const haystack = `${dev.deviceKey} ${dev.name} ${dev.mac || ''} ${dev.bootId || ''}`.toLowerCase();
      const matchesQuery = !q || haystack.includes(q);
      const matchesStatus =
        statusFilter === 'all' ||
        (statusFilter === 'online' && isOnline) ||
        (statusFilter === 'offline' && !isOnline);
      return matchesQuery && matchesStatus;
    });
  }, [enrichedNodes, search, statusFilter]);

  if (isAuthenticated === null) return null;
  if (!isAuthenticated) {
    return <LoginView onLogin={handleLogin} />;
  }

  return (
    <div className="flex h-screen bg-[#f3f6f5] text-[#172c29] overflow-hidden font-sans">
      <Sidebar />

      <div className="flex-1 flex flex-col h-full overflow-y-auto">
        {/* Header estilo Cuarta Entrega */}
        <header className="bg-[#123b34] text-white px-6 py-7 flex flex-wrap items-center justify-between gap-4">
          <div className="max-w-[1400px] mx-auto w-full flex flex-wrap items-center justify-between gap-4">
            <div>
              <h1 className="text-[25px] font-bold tracking-tight m-0 mb-1.5 leading-tight">
                CUARTA ENTREGA PROYECTO INVERNADEROS
              </h1>
              <p className="text-[1.1rem] font-bold text-[#b8d7cf] m-0">
                SEGURIDAD IOT - CIBERSEGURIDAD
              </p>
              <p className="text-sm text-[#b8d7cf] m-0 mt-1">
                Telemetría por invernadero | ESP-NOW → NodeMCU Coordinador → AWS API
              </p>
            </div>

            <Link
              href="/encryption"
              className="inline-flex items-center gap-2 px-3.5 py-2 rounded-xl bg-white/10 hover:bg-white/15 border border-white/15 text-xs font-mono text-[#e1f5e9] transition-colors"
            >
              <ShieldCheck className="w-4 h-4 text-[#4ade80]" />
              <span>
                Cifrado E2E ({gatewayStatus?.totalEncryptedSyncs ?? 0} syncs)
              </span>
            </Link>
          </div>
        </header>

        <main className="max-w-[1400px] w-full mx-auto p-6 flex-1">
          {/* Resumen de 4 tarjetas */}
          <div className="grid grid-cols-1 sm:grid-cols-2 lg:grid-cols-4 gap-3 mb-6">
            <div className="bg-white border border-[#dce5e0] rounded-[14px] p-[18px] flex items-center gap-3.5">
              <span className="grid place-items-center w-[42px] h-[42px] rounded-[11px] bg-[#edf5f1] text-[#226b55] shrink-0">
                <svg className="w-[25px] h-[25px]" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
                  <rect x="9" y="2" width="6" height="6" rx="1" />
                  <rect x="2" y="16" width="6" height="6" rx="1" />
                  <rect x="16" y="16" width="6" height="6" rx="1" />
                  <path d="M12 8v4M5 16v-4h14v4" />
                </svg>
              </span>
              <section>
                <small className="text-[#62766f] text-xs block">Invernaderos detectados</small>
                <strong className="block text-[30px] leading-tight mt-1 tabular-nums text-[#172c29]">
                  {enrichedNodes.length}
                </strong>
              </section>
            </div>

            <div className="bg-white border border-[#dce5e0] rounded-[14px] p-[18px] flex items-center gap-3.5">
              <span className="grid place-items-center w-[42px] h-[42px] rounded-[11px] bg-[#e4f5ea] text-[#137447] shrink-0">
                <svg className="w-[25px] h-[25px]" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
                  <circle cx="12" cy="12" r="9" />
                  <path d="m8 12 3 3 5-6" />
                </svg>
              </span>
              <section>
                <small className="text-[#62766f] text-xs block">En línea</small>
                <strong className="block text-[30px] leading-tight mt-1 tabular-nums text-[#168052]">
                  {onlineCount}
                </strong>
              </section>
            </div>

            <div className="bg-white border border-[#dce5e0] rounded-[14px] p-[18px] flex items-center gap-3.5">
              <span className="grid place-items-center w-[42px] h-[42px] rounded-[11px] bg-[#fbe9e7] text-[#b42318] shrink-0">
                <svg className="w-[25px] h-[25px]" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
                  <circle cx="12" cy="12" r="9" />
                  <path d="m9 9 6 6m0-6-6 6" />
                </svg>
              </span>
              <section>
                <small className="text-[#62766f] text-xs block">Sin comunicación</small>
                <strong className="block text-[30px] leading-tight mt-1 tabular-nums text-[#b54d3c]">
                  {offlineCount}
                </strong>
              </section>
            </div>

            <div className="bg-white border border-[#dce5e0] rounded-[14px] p-[18px] flex items-center gap-3.5">
              <span className="grid place-items-center w-[42px] h-[42px] rounded-[11px] bg-[#e9eff9] text-[#315c9d] shrink-0">
                <svg className="w-[25px] h-[25px]" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
                  <circle cx="12" cy="12" r="9" />
                  <path d="M12 7v5l3 2" />
                </svg>
              </span>
              <section>
                <small className="text-[#62766f] text-xs block">Última actualización (Chile)</small>
                <strong className="block text-[23px] leading-tight mt-1.5 tabular-nums text-[#172c29]">
                  {formatChileTime(lastUpdated)}
                </strong>
              </section>
            </div>
          </div>

          {/* Barra de herramientas */}
          <div className="flex flex-wrap items-center justify-between gap-2.5 mb-4">
            <h2 className="m-0 text-[19px] font-bold text-[#172c29]">
              Invernaderos registrados
            </h2>
            <div className="flex flex-wrap items-center gap-2">
              <input
                value={search}
                onChange={(e) => handleSearchChange(e.target.value)}
                placeholder="Buscar nombre, número o MAC"
                aria-label="Buscar invernadero"
                className="border border-[#cad8d1] bg-white rounded-lg px-3 py-2 text-sm text-[#183b31] min-w-[220px] focus:outline-none focus:border-[#26936b]"
              />
              <select
                value={statusFilter}
                onChange={(e) => handleFilterChange(e.target.value as 'all' | 'online' | 'offline')}
                aria-label="Estado"
                className="border border-[#cad8d1] bg-white rounded-lg px-3 py-2 text-sm text-[#183b31] focus:outline-none focus:border-[#26936b]"
              >
                <option value="all">Todos</option>
                <option value="online">En línea</option>
                <option value="offline">Sin comunicación</option>
              </select>
              <button
                onClick={() => fetchOverview(true)}
                disabled={refreshing}
                className="border border-[#cad8d1] bg-white hover:bg-[#edf5f1] rounded-lg px-3.5 py-2 text-sm text-[#183b31] inline-flex items-center gap-1.5 transition-colors cursor-pointer"
              >
                <RefreshCw className={`w-3.5 h-3.5 ${refreshing ? 'animate-spin' : ''}`} />
                Actualizar
              </button>
            </div>
          </div>

          {/* Grid de tarjetas por invernadero */}
          {loading ? (
            <div className="p-6 bg-white border border-[#dce5e0] rounded-xl text-[#62766f]">
              Cargando telemetría de invernaderos...
            </div>
          ) : filteredNodes.length === 0 ? (
            <div className="p-6 bg-white border border-[#dce5e0] rounded-xl text-[#62766f]">
              {enrichedNodes.length === 0
                ? 'Aún no hay invernaderos con telemetría almacenada. Enciende tu NodeMCU Coordinador para empezar a recibir datos.'
                : 'No hay coincidencias con el filtro.'}
            </div>
          ) : (
            <div className="grid grid-cols-1 md:grid-cols-2 xl:grid-cols-3 gap-[18px]">
              {filteredNodes.map(({ dev, tel, age, isOnline }) => {
                const tempStr = formatDecimalCL(tel.temperatureC, 1);
                const humStr = formatDecimalCL(tel.airHumidityPct, 1);
                const currentStr = formatDecimalCL(tel.currentMa, 1);
                const powerStr = formatDecimalCL(tel.powerMw, 1);
                const ramKiB = tel.freeHeap !== null && tel.freeHeap !== undefined
                  ? formatDecimalCL(tel.freeHeap / 1024, 1)
                  : null;
                const voltStr = formatDecimalCL(tel.voltage, 2);
                const sensorState = tel.sensorStatus || dev.sensorStatus || 'Operativo';
                const bootId = tel.bootId || dev.bootId || '—';
                const firmware = dev.firmwareVersion || '—';

                return (
                  <article
                    key={dev.id}
                    className={`bg-white border border-[#dce5e0] rounded-[14px] p-[18px] flex flex-col overflow-hidden border-t-4 ${
                      isOnline ? 'border-t-[#26936b]' : 'border-t-[#c35645]'
                    }`}
                  >
                    {/* Cabecera del nodo */}
                    <div className="flex justify-between items-start gap-3 flex-wrap">
                      <div className="flex items-center gap-2.5 min-w-0">
                        <span
                          className={`grid place-items-center w-[42px] h-[42px] rounded-[11px] shrink-0 ${
                            isOnline
                              ? 'bg-[#edf5f1] text-[#226b55]'
                              : 'bg-[#fbe9e7] text-[#b42318]'
                          }`}
                        >
                          <svg className="w-[25px] h-[25px]" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
                            <path d="M3 21V9l9-6 9 6v12H3Z M12 21v-9 M12 16c-5 0-6-4-6-4 4-1 6 1 6 4Zm0-2c0-4 4-6 6-5 0 3-2 5-6 5Z" />
                          </svg>
                        </span>
                        <div className="min-w-0">
                          <small className="text-[#62766f] text-xs block uppercase tracking-wide">
                            NODO {dev.deviceKey}
                          </small>
                          <h2 className="my-0.5 text-[21px] font-bold text-[#172c29] leading-snug truncate">
                            {dev.name}
                          </h2>
                          <small className="text-[#62766f] text-xs block font-mono">
                            MAC: {dev.mac || '—'}
                          </small>
                        </div>
                      </div>

                      <span
                        className={`text-xs font-bold px-2.5 py-1.5 rounded-full whitespace-nowrap ${
                          isOnline
                            ? 'bg-[#e1f5e9] text-[#14643e]'
                            : 'bg-[#fbe8e4] text-[#a33f30]'
                        }`}
                      >
                        {isOnline ? '● En línea' : '● Sin comunicación'}
                      </span>
                    </div>

                    {!isOnline && (
                      <p className="text-[#62766f] text-sm mt-3 mb-0">
                        Últimas mediciones conocidas (no actuales).
                      </p>
                    )}

                    {/* 8 Métricas principales centradas */}
                    <div className="grid grid-cols-2 gap-[9px] my-[18px]">
                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">🌡 Temperatura</span>
                        <b className="block text-[23px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {tempStr ? (
                            <>
                              {tempStr} <small className="text-xs font-normal text-[#62766f]">°C</small>
                            </>
                          ) : '—'}
                        </b>
                      </div>

                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">💧 Humedad</span>
                        <b className="block text-[23px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {humStr ? (
                            <>
                              {humStr} <small className="text-xs font-normal text-[#62766f]">%</small>
                            </>
                          ) : '—'}
                        </b>
                      </div>

                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">⚡ Corriente</span>
                        <b className="block text-[23px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {currentStr ? (
                            <>
                              {currentStr} <small className="text-xs font-normal text-[#62766f]">mA</small>
                            </>
                          ) : '—'}
                        </b>
                      </div>

                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">↯ Potencia</span>
                        <b className="block text-[23px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {powerStr ? (
                            <>
                              {powerStr} <small className="text-xs font-normal text-[#62766f]">mW</small>
                            </>
                          ) : '—'}
                        </b>
                      </div>

                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">▣ RAM disponible</span>
                        <b className="block text-[23px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {ramKiB ? (
                            <>
                              {ramKiB} <small className="text-xs font-normal text-[#62766f]">KiB</small>
                            </>
                          ) : '—'}
                        </b>
                      </div>

                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">◉ RSSI gateway</span>
                        <b className="block text-[23px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {tel.rssi !== null && tel.rssi !== undefined ? (
                            <>
                              {tel.rssi} <small className="text-xs font-normal text-[#62766f]">dBm</small>
                            </>
                          ) : '—'}
                        </b>
                      </div>

                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">▦ Procesador</span>
                        <b className="block text-[23px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {tel.cpuMhz !== null && tel.cpuMhz !== undefined ? (
                            <>
                              {tel.cpuMhz} <small className="text-xs font-normal text-[#62766f]">MHz</small>
                            </>
                          ) : '—'}
                        </b>
                      </div>

                      <div className="border border-[#e1e8e4] rounded-[10px] p-3 min-h-[94px] flex flex-col items-center justify-center text-center">
                        <span className="text-[#62766f] text-xs w-full">◷ Uptime</span>
                        <b className="block text-[21px] mt-1.5 tabular-nums w-full text-[#172c29]">
                          {formatUptime(tel.uptimeSec)}
                        </b>
                      </div>
                    </div>

                    {/* Detalles técnicos (incluye todos los campos restantes de la infografía) */}
                    <div className="grid grid-cols-2 gap-2 text-xs border-t border-[#e1e8e4] pt-3 mb-[18px] text-center">
                      <div className="text-[#62766f]">
                        Voltaje
                        <b className="block mt-0.5 text-[#172c29]">{voltStr ? `${voltStr} V` : '—'}</b>
                      </div>
                      <div className="text-[#62766f]">
                        Canal Wi-Fi
                        <b className="block mt-0.5 text-[#172c29]">
                          {tel.wifiChannel !== null && tel.wifiChannel !== undefined ? tel.wifiChannel : '—'}
                        </b>
                      </div>
                      <div className="text-[#62766f]">
                        Estado sensor
                        <b className="block mt-0.5 text-[#172c29]">{sensorState}</b>
                      </div>
                      <div className="text-[#62766f]">
                        Fragmentación RAM
                        <b className="block mt-0.5 text-[#172c29]">
                          {tel.heapFragmentation !== null && tel.heapFragmentation !== undefined
                            ? `${tel.heapFragmentation} %`
                            : '—'}
                        </b>
                      </div>
                      <div className="text-[#62766f]">
                        Última comunicación
                        <b className="block mt-0.5 text-[#172c29] tabular-nums">
                          {formatChileDateTime(tel.timestamp || dev.lastSeenAt)}
                        </b>
                      </div>
                      <div className="text-[#62766f]">
                        Antigüedad del dato
                        <b className="block mt-0.5 text-[#172c29] tabular-nums">{age.label}</b>
                      </div>
                      <div className="text-[#62766f]">
                        Firmware
                        <b className="block mt-0.5 text-[#172c29] font-mono truncate">{firmware}</b>
                      </div>
                      <div className="text-[#62766f]">
                        Boot ID
                        <b className="block mt-0.5 text-[#172c29] font-mono truncate">{bootId}</b>
                      </div>
                      <div className="text-[#62766f]">
                        Secuencia / Vecinos
                        <b className="block mt-0.5 text-[#172c29] tabular-nums">
                          #{tel.sequence ?? '—'} · {tel.neighborCount ?? '—'} vec.
                        </b>
                      </div>
                      <div className="text-[#62766f]">
                        Reenviados
                        <b className="block mt-0.5 text-[#172c29] tabular-nums">
                          {tel.forwardedMessages ?? '—'}
                        </b>
                      </div>
                    </div>

                    {/* Banda inferior de estado */}
                    <div
                      className={`mt-auto -mx-[18px] -mb-[18px] py-[15px] px-2.5 text-white flex items-center justify-center gap-2 text-[13px] font-bold tracking-[0.3px] text-center ${
                        isOnline ? 'bg-[#137447]' : 'bg-[#b42318]'
                      }`}
                    >
                      {isOnline ? (
                        <svg className="w-[22px] h-[22px] shrink-0" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
                          <circle cx="12" cy="12" r="9" />
                          <path d="m8 12 3 3 5-6" />
                        </svg>
                      ) : (
                        <svg className="w-[22px] h-[22px] shrink-0" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
                          <circle cx="12" cy="12" r="9" />
                          <path d="m9 9 6 6m0-6-6 6" />
                        </svg>
                      )}
                      <span>{isOnline ? 'ACTIVO · RECIBIENDO TELEMETRÍA' : 'SIN COMUNICACIÓN'}</span>
                    </div>
                  </article>
                );
              })}
            </div>
          )}

          <footer className="mt-6 text-xs text-[#62766f]">
            En línea: última recepción ≤ 35 s. RSSI corresponde al enlace Wi-Fi del concentrador con el router, no al enlace ESP-NOW. — indica dato no disponible. Solo se muestran nodos con telemetría almacenada.
          </footer>
        </main>
      </div>
    </div>
  );
}
