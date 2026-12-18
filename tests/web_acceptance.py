"""Exercise the C++ web application over HTTP and verify the terminal reads its data."""
import http.cookiejar
import re
import socket
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timedelta, timezone
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import urlencode
from urllib.request import HTTPCookieProcessor, Request, build_opener, urlopen

PASSWORD = "renthub-test-demo-2026"
DHAKA = timezone(timedelta(hours=6))


class Browser:
    def __init__(self, base):
        self.base = base
        self.client = build_opener(HTTPCookieProcessor(http.cookiejar.CookieJar()))

    def get(self, path, expected=200):
        return self.request(path, expected=expected)

    def request(self, path, data=None, expected=200):
        request = Request(self.base + path, data=urlencode(data).encode() if data is not None else None)
        try:
            response = self.client.open(request, timeout=7)
        except HTTPError as error:
            response = error
        with response:
            body = response.read().decode()
            if response.code != expected:
                detail = re.search(r'<p role="alert">([^<]+)', body)
                raise AssertionError(
                    f"{path} {data.get('action') if data else ''}: expected {expected}, "
                    f"got {response.code}. {detail.group(1) if detail else body[:480]}"
                )
        return body

    def token(self):
        match = re.search(r'name="csrf" value="([a-f0-9]{64})"', self.get("/account"))
        assert match, "No CSRF token in form"
        return match[1]

    def act(self, action, expected=200, **values):
        return self.request("/act", {"action": action, "csrf": self.token(), **values}, expected)

    def register(self, user_id, role):
        profile = dict(name="Demo customer", phone="01700000000", address="Uttara", identification="DEMO123")
        return self.act("register", id=user_id, password=PASSWORD, role=role, **profile)


SQL_HELPER = None


def sql(database, statement):
    return subprocess.run([SQL_HELPER, database, statement], check=True, capture_output=True, text=True,
                          timeout=20).stdout


def fixture_pickup_now(database, customer):
    """Move the fixture booking into its real-time pickup window without changing system time."""
    now = datetime.now(DHAKA).replace(tzinfo=None, microsecond=0)
    start = (now - timedelta(seconds=60)).strftime("%Y-%m-%d %H:%M:%S")
    end = (now + timedelta(seconds=1800)).strftime("%Y-%m-%d %H:%M:%S")
    assert re.fullmatch(r"[A-Za-z0-9_-]+", customer)
    where = f"customer_user_id = '{customer}' AND business_owner_id = 'shop-a' AND equipment_title = 'Cinema camera'"
    count, = sql(database, f"SELECT COUNT(*) FROM booking WHERE {where}").split()
    assert count == "1", "Missing test booking"
    sql(database, f"UPDATE booking SET start_at = '{start}', end_at = '{end}' WHERE {where}")
    sql(database, "UPDATE renthub_meta SET revision = revision + 1 WHERE id = 1")


def wait_server(base):
    for attempt in range(60):
        try:
            with urlopen(base + "/", timeout=1) as response:
                assert response.status == 200
                return
        except URLError:
            time.sleep(0.15)
    raise AssertionError("RentHub web server never became ready")


def verify(base, database, terminal):
    admin, owner, second, customer, competitor = [Browser(base) for _ in range(5)]
    assert "Rent gear for your next project." in customer.get("/")
    assert "color-scheme" in customer.get("/assets/styles.css")
    customer.request("/act", {"action": "login", "id": "admin", "password": PASSWORD}, 403)
    admin.act("login", id="admin", password=PASSWORD)
    assert "Platform administration" in admin.get("/dashboard")

    owner_form = owner.get("/account?mode=register&role=owner")
    assert "Business name" in owner_form and "Identification reference" not in owner_form
    assert "BDT 1000.00" in owner_form
    customer_form = customer.get("/account?mode=register")
    assert "Identification reference" in customer_form and "Business address" not in customer_form
    owner.act("register", id="shop-a", password=PASSWORD, role="owner", expected=400)
    shops = [(owner, "shop-a", "Uttara Studio", "Cinema camera"),
             (second, "shop-b", "Dhaka Gear", "HD projector")]
    for index, (browser, actor, name, title) in enumerate(shops, 1):
        pending = browser.act("register", id=actor, password=PASSWORD, role="owner", business=name, address="Uttara")
        assert "Pending review" in pending and "Create listing" not in pending
        listing = dict(name=title, stock=1, hourly="250.50", daily="1200.00", deposit="100.00",
                       branch=0, category=index, description="Inspected equipment")
        browser.act("add-listing", expected=403, **listing)
        assert name in admin.get("/dashboard")
        if index == 2:
            admin.act("admission", owner=actor, decision=2)
            browser.act("add-listing", expected=403, **listing)
            browser.act("apply", name=name, address="Uttara")
        admin.act("admission", owner=actor, decision=1)
        browser.act("branch", branch=0, name="Uttara branch", address="Uttara")
        listing["branch"] = index
        browser.act("add-listing", **listing)
        assert title in admin.get("/dashboard")
    admin.act("plan", expected=403)
    assert "Uttara Studio" in customer.get("/?category=1")
    assert "Cinema camera" in customer.get("/?category=1&supplier=shop-a")
    assert "Cinema camera" not in customer.get("/?category=1&supplier=shop-b")
    results = customer.get("/?keyword=missing+CINema+projector")
    assert "Cinema camera" in results and "HD projector" in results
    assert "No matching equipment" in customer.get("/?keyword=zzzx")
    owner.act("service", listing=1, name="Battery kit", fee="50.00")
    second.act("pricing", expected=403, listing=1, hourly="50.00", daily="900.00", deposit="100.00")
    assert "Cinema camera" in customer.get("/?location=Uttara")
    assert "HD projector" in customer.get("/?location=Uttara")
    assert "Cinema camera" not in customer.get("/?category=2")
    customer.register("renter", "customer")
    competitor.register("competitor", "customer")
    customer.act("admission", expected=403, owner="shop-a", decision=1)
    date = (datetime.now(DHAKA) + timedelta(days=3)).replace(hour=13, minute=0, second=0, microsecond=0)
    selected = dict(listing=1, pickup=date.isoformat(timespec="minutes")[:16], basis="day", periods=1, quantity=1, service0=1)
    quote = customer.get("/quote?" + urlencode(selected))
    assert "1 units available" in quote and "Battery kit" in quote and "BDT 1350.00" in quote
    customer.act("add-cart", **selected)
    competitor.act("add-cart", **selected)
    with ThreadPoolExecutor(2) as pool:
        def attempt(browser):
            try:
                page = browser.act("checkout")
                return "placed" if "Order #1 placed." in page else "unexpected response"
            except AssertionError as error:
                return "unavailable" if "got 400" in str(error) else str(error)

        outcomes = list(pool.map(attempt, [customer, competitor]))
    assert sorted(outcomes) == ["placed", "unavailable"], outcomes
    winner, winner_id = (customer, "renter") if outcomes[0] == "placed" else (competitor, "competitor")
    loser = competitor if winner is customer else customer
    assert "Pending approval" in winner.get("/dashboard")
    owner.act("decision", booking=1, approve=1)
    owner.act("payment", booking=1, reference="RENT-DEMO-01")
    assert "Rental payment receipt RR-1" in winner.get("/receipt?id=1")
    loser.get("/receipt?id=1", 404)
    admin.act("moderate", account="shop-b", restrict=1, reason="Demo moderation")
    assert "HD projector" not in loser.get("/?all=1")
    admin.act("moderate", account="shop-b", restrict=0, reason="Demo restored")
    assert "HD projector" in loser.get("/?all=1")
    fixture_pickup_now(database, winner_id)

    owner.act("handover", booking=1, identification="DEMO123", note="Camera and battery tested")
    owner.act("return", booking=1, note="Camera and battery received")
    owner.act("inspect", booking=1, unit=1, passed=1, note="Working order")
    owner.act("settle", booking=1, reference="DEPOSIT-RETURN-01")
    assert "Deposit returned" in winner.get("/dashboard")
    assert "Working order" in owner.get("/passport?listing=1&unit=1")
    assert "Daily check" in admin.get("/dashboard") or "Last daily check" in admin.get("/dashboard")
    interactive = subprocess.run([terminal, str(database)], input=f"1\n{winner_id}\n{PASSWORD}\n4\n0\n0\n",
                                 text=True, capture_output=True, check=True, timeout=12)
    assert "Completed" in interactive.stdout and "Cinema camera" in interactive.stdout


def main():
    global SQL_HELPER
    terminal, web, SQL_HELPER = sys.argv[1:4]
    db = f"renthub_web_acceptance_{os.getpid()}"
    try:
        subprocess.run([terminal, "--setup-admin", str(db)], input=f"{PASSWORD}\n{PASSWORD}\n",
                       text=True, check=True, capture_output=True, timeout=10)
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        with subprocess.Popen([web, str(db), str(port)], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) as server:
            try:
                base = f"http://127.0.0.1:{port}"
                wait_server(base)
                verify(base, db, terminal)
                print("C++ web acceptance passed, including concurrent checkout and CLI access to the same database.")
            finally:
                server.terminate()
                server.wait(timeout=10)
    finally:
        sql("-", f"DROP DATABASE IF EXISTS `{db}`")


if __name__ == "__main__":
    main()
