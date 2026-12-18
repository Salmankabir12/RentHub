FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends cmake g++ make libssl-dev libmysqlclient-dev
WORKDIR /app
COPY CMakeLists.txt .
COPY third_party/ third_party/
COPY src/ src/
COPY public/ public/
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=MinSizeRel && cmake --build build --parallel 1 && strip build/renthub_web

FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates libmysqlclient21 libssl3t64 libstdc++6 && rm -rf /var/lib/apt/lists/*
WORKDIR /app
COPY --from=build /app/build/renthub_web .
COPY --from=build /app/build/public ./public/
USER 10001:10001
EXPOSE 10000
ENTRYPOINT ["/app/renthub_web"]
