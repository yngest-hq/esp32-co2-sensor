# Security

## Reporting a vulnerability

Please do not open a public issue for a security problem.

Write to **hello@yngest.com** with "Security" in the subject. Tell us what you found, which version of this project, of the yngest component and of ESP-IDF, and how to reproduce it. A proof of concept helps but is not required.

What happens next:

- We confirm that we received your report.
- We tell you what we found and what we plan to do. Fixes go into a new version of this project, with a note in the [changelog](CHANGELOG.md).
- We credit you in the release notes, unless you prefer not to be named.

Problems in the yngest component itself are handled the same way; problems in ESP-IDF go to Espressif.

## What counts

Anything that lets someone read or change a device's key, certificate, twin or readings without permission, write into the database through the dashboard role, or install firmware that yngest did not sign.
