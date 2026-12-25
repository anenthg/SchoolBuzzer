# Btrack Parent API notes

Unofficial notes on the two calls this firmware makes, observed from the
`com.uffizio.btrackparent` Android app (2.80.0) using the author's own account.
They may change or stop working at any time. Use them only with your own account.

Base URL: `https://smartbus.uffizio.com/mobileservice`

Every request carries these query parameters:

```
UserId=<parentId>&ProjectId=<projectId>&PackageName=com.uffizio.btrackparent
&devicetype=android&VersionInfo=2.80.0&AppType=SBparent
```

## Auth

Login returns a bearer JWT access token valid for 30 minutes. The firmware logs
in again every 25 minutes, or after an HTTP 401.

## doSchoolParentLogin

`POST /mobileservice`, `application/x-www-form-urlencoded`

Main fields: `method=doSchoolParentLogin`, `ParentId`, `MobileNumber`, `ImeiNo`
(any stable string), `Password`, `VerificationPassword`, `ProjectId`. See
`login()` in [SchoolBuzzer.ino](SchoolBuzzer.ino) for the full list.

The token is in `DATA.access_token`.

## getBusLiveTrackingData

`POST /mobileservice?method=getBusLiveTrackingData&...`, `application/json`,
with `Authorization: Bearer <access_token>`

```json
{
  "project_id": 0,
  "time_zone": "Asia/Kolkata",
  "date_format": "dd-MM-yyyy",
  "time_format": "12",
  "extra_filter": { "bus_id": "<busId>", "parent_id": "<parentId>", "student_id": "<studentId>" }
}
```

Response, trimmed, with made-up values:

```json
{
  "result": 1,
  "data": [{
    "latitude": 12.34567,
    "longitude": 76.54321,
    "vehicle_status": "Stop",
    "location": "Example Road",
    "data_receive_millis_utc": 1700000000000
  }]
}
```

`data_receive_millis_utc` is the time of the last GPS fix. When no trip is
running, the API returns the last known position.
