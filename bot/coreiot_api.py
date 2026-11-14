"""Client nhỏ cho CoreIOT (ThingsBoard) REST API, dùng tài khoản người dùng."""
import threading
import time

import requests


class RpcTimeout(Exception):
    """Thiết bị không trả lời RPC trong thời gian chờ (HTTP 408/504 hoặc hết thời gian HTTP)."""


class DeviceOffline(Exception):
    """CoreIOT báo thiết bị không có kết nối MQTT để nhận RPC (HTTP 409)."""


class CoreIOT:
    def __init__(self, host, username, password, device_id):
        self.base = host.rstrip("/")
        self.username = username
        self.password = password
        self.device_id = device_id
        self._token = None
        self._token_ts = 0
        self._lock = threading.Lock()   # telebot và luồng đẩy alarm gọi song song

    # JWT của ThingsBoard hết hạn sau ~2.5 giờ; đăng nhập lại mỗi giờ cho chắc
    def _headers(self):
        with self._lock:
            if not self._token or time.time() - self._token_ts > 3600:
                r = requests.post(f"{self.base}/api/auth/login",
                                  json={"username": self.username, "password": self.password}, timeout=10)
                r.raise_for_status()
                self._token = r.json()["token"]
                self._token_ts = time.time()
            return {"X-Authorization": f"Bearer {self._token}"}

    def _get(self, path, **params):
        r = requests.get(f"{self.base}{path}", headers=self._headers(), params=params, timeout=10)
        r.raise_for_status()
        return r.json()

    def latest(self, keys):
        data = self._get(f"/api/plugins/telemetry/DEVICE/{self.device_id}/values/timeseries", keys=",".join(keys))
        return {k: (v[0]["value"], v[0]["ts"]) for k, v in data.items() if v}

    def history(self, key, hours, agg="AVG", points=24):
        end = int(time.time() * 1000)
        start = end - int(hours * 3600 * 1000)
        interval = max(60_000, (end - start) // points)
        # orderBy=ASC: cũ trước, mới sau (mặc định ThingsBoard trả DESC, làm Claude đọc ngược xu hướng)
        data = self._get(f"/api/plugins/telemetry/DEVICE/{self.device_id}/values/timeseries",
                         keys=key, startTs=start, endTs=end, agg=agg, interval=interval, limit=points,
                         orderBy="ASC")
        return [(p["ts"], p["value"]) for p in data.get(key, [])]

    def active_alarms(self, page_size=20):
        """Alarm đang hoạt động, mới trước. Mỗi phần tử có id (UUID) để nhận ra alarm mới."""
        data = self._get(f"/api/alarm/DEVICE/{self.device_id}", searchStatus="ACTIVE", pageSize=page_size, page=0,
                         sortProperty="createdTime", sortOrder="DESC")
        return [{"id": (a.get("id") or {}).get("id"), "type": a["type"], "severity": a["severity"],
                 "created": a["createdTime"], "details": a.get("details")} for a in data.get("data", [])]

    def rpc(self, method, params, timeout_ms=8000):
        """RPC hai chiều. Ném RpcTimeout / DeviceOffline thay cho lỗi HTTP thô."""
        try:
            r = requests.post(f"{self.base}/api/plugins/rpc/twoway/{self.device_id}", headers=self._headers(),
                              json={"method": method, "params": params, "timeout": timeout_ms},
                              timeout=timeout_ms / 1000 + 7)
        except requests.Timeout as e:
            raise RpcTimeout("hết thời gian chờ HTTP") from e
        if r.status_code in (408, 504):
            raise RpcTimeout(f"HTTP {r.status_code}")
        if r.status_code == 409:
            raise DeviceOffline("HTTP 409")
        r.raise_for_status()
        return r.json() if r.content else {}

    def set_shared(self, attrs):
        r = requests.post(f"{self.base}/api/plugins/telemetry/DEVICE/{self.device_id}/SHARED_SCOPE",
                          headers=self._headers(), json=attrs, timeout=10)
        r.raise_for_status()
