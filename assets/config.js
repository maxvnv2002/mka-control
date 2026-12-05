// Web contract only. This does not configure the LoRa radio packet.
export const config = {
  source: 'sse', // Use ?source=mock for development with the standalone web server.
  mockUrl: './data/telemetry.mock.json',
  sseUrl: '/api/telemetry/events',
  stationStatusUrl: '/api/station/status',
  latestUrl: '/api/telemetry/latest',
  commandsUrl: '/api/commands',
  powerUrl: '/api/radio',
  stationPollMs: 5000,
  stationTimeUrl: '/api/station/time',
  staleAfterMs: 10000,
  gapAfterMs: 10000,
  maxHistory: 1800,
  maxChartPoints: 360,
  map: {
    tileUrl: 'https://tile.openstreetmap.org/{z}/{x}/{y}.png',
    attribution: '&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a> contributors',
    maxZoom: 19,
    // KubSU main campus, Stavropolskaya 149, Krasnodar.
    // Approximate campus location: https://www.wikidata.org/wiki/Q4243514
    initialCenter: [45.01944, 39.03083],
    initialZoom: 15,
    launch: [45.01944, 39.03083],
    // Initial placement at KubSU; replace with the receiver's measured coordinates.
    station: [45.01944, 39.03083],
  },
};
