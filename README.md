# RentHub for Render

This is the C++20 website deployment for the CSE327 project. It uses a dedicated MySQL-compatible database on TiDB Cloud. The local XAMPP project and its data are separate.

## First deployment

1. In TiDB Cloud, choose a free Starter instance with MySQL compatibility. Choose Singapore if available, or the same region as the Render service. Use a fresh instance for the course. Do not import personal records from XAMPP.
2. Create an empty database named `renthub` and use a dedicated database user with permissions for its tables. The first run creates the tables. Copy the hostname, SQL port, username and password from Connect. Keep passwords in the provider dashboards.
3. In Render, select the `render` branch of the RentHub repository. Use Docker, the root `Dockerfile`, the free plan, Singapore, and health check path `/healthz`. Name the service `renthub327`. The only accepted public hostname is `renthub327.onrender.com`. For manual deployments, use **Manual Deploy → Deploy latest commit** after pushing updates.
4. Enter `RENTHUB_DB_HOST` as a hostname without a protocol or port. Enter the complete `RENTHUB_DB_USER` including any prefix and provide `RENTHUB_DB_PASSWORD`. The configured SQL port is 4000. If the connection screen specifies another port, update `RENTHUB_DB_PORT` first. TLS certificate and hostname verification are mandatory.
5. Render supplies `PORT` and `RENDER_EXTERNAL_HOSTNAME`. For manual setup, generate a private `RENTHUB_INITIAL_ADMIN_PASSWORD` in Render. The Blueprint generates this value automatically. The first successful startup uses this secret to create the admin account. Store it in a password manager. Replacing this variable does not change an existing password.
6. Test /healthz, then sign in at /account as admin. Check a business application, approval, category search, checkout and a restart with fictional test data. Sessions are held in memory, so sign in again after restarts.

## Runtime

The Dockerfile builds the C++ website with Ubuntu 24.04, OpenSSL 3 and the MySQL client library. The runtime runs as an unprivileged user. No local SQL dump, terminal setup utility, passwords or account files are included. Keep this as a single instance. The application reads a complete snapshot per request and serializes updates, so the database and web server should be close together. A free service may sleep between visits.

## Category photo credits
Photos from [Unsplash](https://unsplash.com/license) are stored in `public/images/categories/`.

File | Photographer and original photo
--- | ---
cameras.jpg | [Michael Soledad](https://unsplash.com/photos/black-sony-camera-with-tripod-5vzFrfYJruA)
projectors.jpg | [Projector1](https://unsplash.com/photos/a-white-projector-sitting-on-top-of-a-wooden-table-0VRMfiXG7Qk)
audio.jpg | [Henry Kobutra](https://unsplash.com/photos/a-close-up-of-a-microphone-on-a-stand-E732SpghaMs)
sports.jpg | [Kateryna Hliznitsova](https://unsplash.com/photos/a-tennis-racket-and-two-tennis-balls-on-a-tennis-court-DNgXjCaKf74)
bicycles.jpg | [Teo Zac](https://unsplash.com/photos/a-bicycle-leaning-against-a-white-brick-wall-DQlsy191YxM)
computer.jpg | [Sandisk](https://unsplash.com/photos/portable-ssd-coffee-and-stationery-on-a-grid-mat--oFU4FKenNI)
