"""Client nhỏ cho CoreIOT (ThingsBoard) REST API, dùng tài khoản người dùng."""
import time

import requests


class CoreIOT:
    def __init__(self, host, username, password, device_id):
        self.base = host.rstrip("/")
        self.username = username
        self.password = password
        self.device_id = device_id
        self._token = None
        self._token_ts = 0

    # JWT của ThingsBoard hết hạn sau ~2.5 giờ; đăng nhập lại mỗi giờ cho chắc
    def _headers(self):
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
        data = self._get(f"/api/plugins/telemetry/DEVICE/{self.device_id}/values/timeseries",
                         keys=key, startTs=start, endTs=end, agg=agg, interval=interval, limit=points)
        return [(p["ts"], p["value"]) for p in data.get(key, [])]

    def active_alarms(self):
        data = self._get(f"/api/alarm/DEVICE/{self.device_id}", searchStatus="ACTIVE", pageSize=10, page=0,
                         sortProperty="createdTime", sortOrder="DESC")
        return [{"type": a["type"], "severity": a["severity"], "created": a["createdTime"],
                 "details": a.get("details")} for a in data.get("data", [])]

    def rpc(self, method, params, timeout_ms=8000):
        r = requests.post(f"{self.base}/api/plugins/rpc/twoway/{self.device_id}", headers=self._headers(),
                          json={"method": method, "params": params, "timeout": timeout_ms}, timeout=15)
        r.raise_for_status()
        return r.json() if r.content else {}

    def set_shared(self, attrs):
        r = requests.post(f"{self.base}/api/plugins/telemetry/DEVICE/{self.device_id}/SHARED_SCOPE",
                          headers=self._headers(), json=attrs, timeout=10)
        r.raise_for_status()
