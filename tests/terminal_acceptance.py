"""Run the RentHub terminal acceptance checks with fictional data in a temporary database."""

import argparse
from datetime import datetime, timedelta, timezone
from pathlib import Path
import os
import statistics
import subprocess
import time


DEMO_PASSWORD = "RentHub rehearsal only!"
DEMO_ID = "REFERENCE-DEMO"
DHAKA_TIME = timezone(timedelta(hours=6))


SQL_HELPER = None


def sql(database, statement):
    """Run SQL on XAMPP through the renthub_test_sql helper (one statement per call)."""
    output = ""
    for part in filter(None, (piece.strip() for piece in statement.split(";"))):
        output = subprocess.run([SQL_HELPER, database, part], check=True, capture_output=True, text=True,
                                timeout=20).stdout
    return output


def require_text(output, expected):
    if expected not in output:
        raise AssertionError(f"Expected terminal output: {expected!r}")


class Rehearsal:
    def __init__(self, executable, database):
        self.executable = executable
        self.database = database

    def run(self, *inputs, options=(), error=None):
        completed = subprocess.run(
            [self.executable, *options, self.database],
            input="\n".join(map(str, inputs)) + "\n",
            capture_output=True,
            text=True,
            timeout=20,
        )
        if completed.returncode:
            raise AssertionError(f"RentHub exited with {completed.returncode}: {completed.stderr.strip()}")
        if error:
            require_text(completed.stderr, error)
        elif completed.stderr.strip():
            raise AssertionError(f"Unexpected terminal error: {completed.stderr.strip()}")
        return completed.stdout

    def sign_in(self, identifier, *inputs, error=None):
        return self.run(1, identifier, DEMO_PASSWORD, *inputs, 0, 0, error=error)

    def set_fixture_pickup_window(self):
        # Shift the two fixture reservations into the current time window for handover.
        now = datetime.now(DHAKA_TIME).replace(tzinfo=None, microsecond=0)
        start = (now - timedelta(seconds=300)).strftime("%Y-%m-%d %H:%M:%S")
        end = (now + timedelta(seconds=1800)).strftime("%Y-%m-%d %H:%M:%S")
        changed = sql(self.database, "UPDATE booking SET start_at = '" + start + "', end_at = '" + end + "' "
                      "WHERE booking_id IN (1, 2) AND customer_user_id = 'renter' "
                      "AND business_owner_id IN ('owner-a', 'owner-b') AND equipment_title IN ('Camera', 'Projector'); "
                      "SELECT COUNT(*) FROM booking WHERE start_at = '" + start + "'")
        if changed.split()[-1:] != ["2"]:
            raise AssertionError("The fixture booking rows could not be found")


def check_lifecycle(rehearsal, pickup):
    rehearsal.run(DEMO_PASSWORD, DEMO_PASSWORD, options=("--setup-admin",))
    rehearsal.run(3, "owner-a", DEMO_PASSWORD, DEMO_PASSWORD, "Camera Hub", "Uttara", 0)
    rehearsal.run(3, "owner-b", DEMO_PASSWORD, DEMO_PASSWORD, "Projector Hub", "Banani", 0)
    rehearsal.run(2, "renter", DEMO_PASSWORD, DEMO_PASSWORD,
                  "Fictional Customer", "01000000000", "Fictional Address", DEMO_ID, 0, 0)
    rehearsal.run(1, "renter", "wrong password", 0, error="Invalid identifier or password")

    rehearsal.sign_in("admin", 7, "owner-a", 1, 7, "owner-b", 1)
    rehearsal.sign_in("owner-a", 1, "Camera", 1, 200, 1200, 500, 0)
    rehearsal.sign_in("owner-b", 1, "Projector", 1, 300, 1800, 500, 1)
    rehearsal.sign_in("owner-a", 4, 1, "Extra battery", 100)
    rehearsal.sign_in("owner-a", 23, 0, "Studio", "Uttara", 24, 1, 1, 1, "Mirrorless camera")
    require_text(rehearsal.sign_in("owner-a", 10), "BDT 1000.00 per month")

    rehearsal.sign_in("renter", 12, 1, 1, 1, 1, pickup, 1, 1)
    rehearsal.sign_in("renter", 12, 2, 1, 1, 1, pickup, 1)
    output = rehearsal.sign_in("renter", 13, 1, 1, 14)
    for expected in (
        "Pay this business directly: BDT 800.00",
        "Order #1 placed",
        "Booking 1 | Camera x 1 | Pending approval",
        "Booking 2 | Projector x 1 | Confirmed",
    ):
        require_text(output, expected)

    rehearsal.sign_in("owner-b", 5, 1, 1, error="belongs to another business")
    rehearsal.sign_in("owner-a", 5, 1, 1)
    rehearsal.sign_in("renter", 2, 1, 1, 1, 1, pickup, error="Insufficient availability")
    require_text(rehearsal.sign_in("owner-a", 7, 1, "RENT-A"), "Rental payment receipt RR-1")
    rehearsal.sign_in("renter", 6, 2, error="No payment recorded")
    require_text(rehearsal.sign_in("owner-b", 7, 2, "RENT-B"), "Rental payment receipt RR-2")

    rehearsal.set_fixture_pickup_window()
    for booking_id, owner, equipment in ((1, "owner-a", "Camera"), (2, "owner-b", "Projector")):
        rehearsal.sign_in(owner, 13, booking_id, DEMO_ID, "Gear checked")
        rehearsal.sign_in(owner, 14, booking_id, "Equipment received", 15, booking_id, 1, 1, f"{equipment} passed")
        rehearsal.sign_in(owner, 21, booking_id, 1, f"DEPOSIT-{booking_id}")
        require_text(rehearsal.sign_in(owner, 16, booking_id, 1), f"{equipment} passed")
        require_text(rehearsal.sign_in("renter", 6, booking_id), f"Settlement reference: DEPOSIT-{booking_id}")
    output = rehearsal.sign_in("renter", 14)
    require_text(output, "Booking 1 | Camera x 1 | Completed")
    require_text(output, "Booking 2 | Projector x 1 | Completed")
    require_text(rehearsal.sign_in("admin", 1, 10), "Daily availability check completed")
    print("PASS  Two-business checkout, role isolation, payments, handover, inspection and deposits")


def check_recovery(rehearsal, prefix):
    backup = prefix + "_backup"
    restored = prefix + "_restored"
    for command, source, target in (
        ("--backup", rehearsal.database, backup),
        ("--restore", backup, restored),
    ):
        subprocess.run(
            [rehearsal.executable, command, source, target], check=True, capture_output=True, text=True, timeout=20
        )
    recovered = Rehearsal(rehearsal.executable, restored)
    require_text(recovered.sign_in("renter", 14), "Booking 2 | Projector x 1 | Completed")
    require_text(recovered.sign_in("renter", 6, 1), "Settlement reference: DEPOSIT-1")
    print("PASS  XAMPP database backup, recovery and saved receipt")


def check_response_time(rehearsal, pickup):
    for owner, count in (("owner-a", 40), ("owner-b", 8)):
        actions = []
        for index in range(count):
            actions.extend((1, f"Benchmark equipment {index + 1}", 2, 200, 1200, 500, 1))
        rehearsal.sign_in(owner, *actions)

    scenarios = (
        ("Browse", (1,), "Stock:", 50),
        ("Search", (11, "Benchmark equipment", "", 0, "", 0), "Stock:", 48),
        ("Availability", (2, 1, 1, 1, 1, pickup), "Available quantity: 1", 1),
    )
    for name, inputs, output_marker, expected_count in scenarios:
        elapsed = []
        for _ in range(7):
            start = time.perf_counter()
            output = rehearsal.sign_in("renter", *inputs)
            elapsed.append(time.perf_counter() - start)
            if output.count(output_marker) != expected_count:
                raise AssertionError(f"{name} returned an unexpected number of matching results")
        median = statistics.median(elapsed)
        slowest = max(elapsed)
        print(f"      {name:<12} median {median:.3f} s, slowest {slowest:.3f} s")
        if slowest > 3.0:
            raise AssertionError(f"{name} exceeded the proposal's 3-second upper target")
    print("PASS  Response time with 50 listings, including app startup and sign-in")


def main():
    global SQL_HELPER
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path, help="Path to the built RentHub executable")
    parser.add_argument("sql_helper", type=Path, help="Path to the built renthub_test_sql helper")
    args = parser.parse_args()
    executable = args.executable.resolve(strict=True)
    SQL_HELPER = args.sql_helper.resolve(strict=True)
    prefix = f"renthub_rehearsal_{os.getpid()}"
    databases = [prefix, prefix + "_backup", prefix + "_restored"]
    try:
        rehearsal = Rehearsal(executable, prefix)
        future = datetime.now(DHAKA_TIME) + timedelta(days=2)
        pickup = future.strftime("%Y-%m-%d %H:00")
        check_lifecycle(rehearsal, pickup)
        check_recovery(rehearsal, prefix)
        check_response_time(rehearsal, pickup)
    finally:
        for name in databases:
            sql("-", f"DROP DATABASE IF EXISTS `{name}`")


if __name__ == "__main__":
    main()
