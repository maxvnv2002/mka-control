import {trackSegments} from './telemetry.js?v=real-data-2';
import {chooseSitePlacement} from './map-layout.js?v=route-clear-1';

export function createTelemetryMap(config) {
  const container = document.querySelector('[data-map]');
  const notice = container.querySelector('[data-map-notice]');
  if (!window.L) {
    notice.textContent = 'Карта не загрузилась. Обновите страницу.';
    notice.hidden = false;
    container.querySelectorAll('[data-zoom]').forEach(button => { button.disabled = true; });
    return {render() {}, refresh() {}};
  }
  const L = window.L;
  const motionAllowed = !window.matchMedia('(prefers-reduced-motion: reduce)').matches;
  const map = L.map(container.querySelector('[data-map-canvas]'), {
    zoomControl: false, scrollWheelZoom: false, preferCanvas: true,
    zoomAnimation: motionAllowed, fadeAnimation: motionAllowed, markerZoomAnimation: motionAllowed,
  }).setView(config.map.initialCenter, config.map.initialZoom);
  map.attributionControl.setPrefix(false);
  const tiles = L.tileLayer(config.map.tileUrl, {
    maxZoom: config.map.maxZoom, attribution: config.map.attribution,
    referrerPolicy: 'strict-origin-when-cross-origin',
  });
  let failures = 0;
  tiles.on('loading', () => { failures = 0; });
  tiles.on('tileerror', () => {
    failures++;
    notice.textContent = 'Карта не загрузилась. Проверьте интернет.';
    notice.hidden = false;
  });
  tiles.on('load', () => { if (!failures) notice.hidden = true; });
  tiles.addTo(map);
  L.control.scale({imperial: false, position: 'bottomleft'}).addTo(map);
  const validLocation = value => Array.isArray(value) && value.length === 2 &&
    Number.isFinite(value[0]) && Math.abs(value[0]) <= 90 &&
    Number.isFinite(value[1]) && Math.abs(value[1]) <= 180;
  const launch = validLocation(config.map.launch) ? config.map.launch : null;
  const station = validLocation(config.map.station) ? config.map.station : null;
  const sharedLocation = launch && station && launch.every((value, i) => value === station[i]);
  const fixedLocations = [launch, station].filter(Boolean);
  const siteIcons = {
    launch: '<path d="M5 21V4m0 0c5-4 9 4 14 0v10c-5 4-9-4-14 0"/>',
    station: '<path d="M12 11v10m-4 0h8M8 5a5 5 0 0 0 0 7m8-7a5 5 0 0 1 0 7M5 2a9 9 0 0 0 0 13M19 2a9 9 0 0 1 0 13"/><circle cx="12" cy="8" r="1.5"/>',
  };
  const sites = [];
  let openSite = null;
  function siteIcon(type, x, y) {
    const anchorX = 22 - x, anchorY = 22 - y;
    const leaderX = Math.max(4, Math.min(40, anchorX));
    const leaderY = Math.max(4, Math.min(40, anchorY));
    const html = `<svg class="map-site-leader" viewBox="0 0 44 44" aria-hidden="true"><path d="M${leaderX} ${leaderY} L${anchorX} ${anchorY}"/><circle cx="${anchorX}" cy="${anchorY}" r="2"/></svg><span class="map-site-badge"><svg class="icon" viewBox="0 0 24 24" aria-hidden="true">${siteIcons[type]}</svg></span>`;
    return L.divIcon({className: `map-site-marker map-site-${type}`, html,
      iconSize: [44, 44], iconAnchor: [anchorX, anchorY], tooltipAnchor: [x, y - 22], popupAnchor: [x, y - 22]});
  }
  function addSite(location, type, label, description) {
    if (!location) return;
    const site = L.marker(location, {
      icon: siteIcon(type, sharedLocation ? (type === 'launch' ? -30 : 30) : 0, 72),
      title: description, alt: description, keyboard: true, riseOnHover: true,
    }).addTo(map);
    site.getElement().setAttribute('aria-label', description);
    site.bindTooltip(label, {permanent: true, direction: 'top', offset: [0, -5], opacity: 1, className: 'map-site-label'});
    const details = document.createElement('div');
    const heading = document.createElement('strong');
    heading.textContent = description;
    const coordinates = document.createElement('div');
    coordinates.className = 'mono';
    coordinates.textContent = location.map(value => value.toLocaleString('ru-RU', {minimumFractionDigits: 5, maximumFractionDigits: 5})).join('; ');
    details.append(heading, coordinates);
    site.bindPopup(details);
    site.on('popupopen', () => { openSite = site; });
    site.on('popupclose', () => { if (openSite === site) openSite = null; });
    sites.push({site, type, location, description});
  }
  addSite(launch, 'launch', 'Старт', 'Старт МКА');
  addSite(station, 'station', 'Станция', 'Наземная станция');
  container.addEventListener('keydown', event => {
    if (event.key !== 'Escape' || !openSite) return;
    const site = openSite;
    map.closePopup();
    site.getElement()?.focus();
    event.preventDefault();
    event.stopPropagation();
  }, true);
  if (fixedLocations.length) map.fitBounds(L.latLngBounds(fixedLocations), {padding: [90, 90], maxZoom: config.map.initialZoom, animate: false});
  const route = L.polyline([], {color: '#11766e', weight: 2.5}).addTo(map);
  const siteGroups = sharedLocation ? [{sites}] : sites.map(site => ({sites: [site]}));
  function layoutSites() {
    const viewport = map.getSize();
    const segments = route.getLatLngs().map(segment => segment.map(point => map.latLngToContainerPoint(point)));
    for (const group of siteGroups) {
      if (!group.sites.length) continue;
      const origin = map.latLngToContainerPoint(group.sites[0].location);
      if (origin.x < 0 || origin.y < 0 || origin.x > viewport.x || origin.y > viewport.y) continue;
      const labels = group.sites.map(({site}) => {
        const rect = site.getTooltip().getElement()?.getBoundingClientRect();
        return {width: rect?.width || 64, height: rect?.height || 25};
      });
      const placement = chooseSitePlacement(origin, segments, viewport, labels, group.offset);
      group.offset = placement.offset;
      group.sites.forEach((record, index) => {
        const {x, y} = placement.badges[index];
        if (record.x === x && record.y === y) return;
        record.x = x; record.y = y;
        record.site.setIcon(siteIcon(record.type, x, y));
        record.site.getElement().setAttribute('aria-label', record.description);
        record.site.getTooltip().update();
      });
    }
  }
  map.on('moveend zoomend resize', layoutSites);
  layoutSites();
  let marker = null, lastPosition = null, session = null, following = true, first = true, gpsAvailable = false;
  const followButton = container.querySelector('[data-zoom="reset"]');
  const zoomInButton = container.querySelector('[data-zoom="in"]');
  const zoomOutButton = container.querySelector('[data-zoom="out"]');
  function setFollowing(value) {
    following = value;
    followButton.setAttribute('aria-pressed', String(value));
    followButton.title = value ? 'Автоследование включено' : 'Центрировать и следовать за аппаратом';
  }
  function updateZoomControls() {
    zoomInButton.disabled = map.getZoom() >= map.getMaxZoom();
    zoomOutButton.disabled = map.getZoom() <= map.getMinZoom();
  }
  map.on('zoomend', updateZoomControls);
  map.on('dragstart', () => setFollowing(false));
  map.on('keydown', event => {
    if (['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].includes(event.originalEvent.key)) setFollowing(false);
  });
  updateZoomControls();
  container.querySelectorAll('[data-zoom]').forEach(button => button.addEventListener('click', () => {
    if (button.dataset.zoom === 'reset') {
      setFollowing(!following);
      if (following && lastPosition) map.setView(position(lastPosition), map.getZoom(), {animate: false});
    } else {
      if (button.dataset.zoom === 'in') map.zoomIn(); else map.zoomOut();
    }
  }));
  new ResizeObserver(() => map.invalidateSize({pan: false})).observe(container);
  const position = packet => [packet.data.gps.latitude_deg, packet.data.gps.longitude_deg];
  function refresh() {
    if (!marker || !lastPosition) return;
    const stale = !gpsAvailable || Date.now() - lastPosition.timestamp_ms > config.staleAfterMs;
    marker.setStyle({color: stale ? '#ad7136' : '#11766e', fillColor: stale ? '#ad7136' : '#11766e', fillOpacity: stale ? 0 : 1});
    const label = document.createElement('span');
    label.textContent = `МКА · ${stale ? 'последняя GPS-позиция' : 'GPS'} · ${new Date(lastPosition.timestamp_ms).toLocaleTimeString('ru-RU')}`;
    marker.setTooltipContent(label);
  }
  return {
    refresh,
    render(history) {
      if (!history.length) return;
      if (session !== history[0].session_id) {
        session = history[0].session_id;
        lastPosition = null; first = true;
        if (marker) map.removeLayer(marker);
        marker = null;
        route.setLatLngs([]);
        followButton.disabled = true;
      }
      const segments = trackSegments(history, config.gapAfterMs);
      gpsAvailable = history.at(-1).data.gps.valid;
      lastPosition = [...history].reverse().find(packet => packet.data.gps.valid) || lastPosition;
      route.setLatLngs(segments);
      if (!lastPosition) { layoutSites(); return; }
      followButton.disabled = false;
      if (!marker) {
        marker = L.circleMarker(position(lastPosition), {radius: 6, color: '#11766e', weight: 2, fillColor: '#11766e', fillOpacity: 1})
          .bindTooltip(document.createElement('span'), {direction: 'top'}).addTo(map);
      } else marker.setLatLng(position(lastPosition));
      refresh();
      if (first) {
        const bounds = route.getBounds();
        fixedLocations.forEach(location => bounds.extend(location));
        map.fitBounds(bounds, {paddingTopLeft: [90, 110], paddingBottomRight: [90, 110], maxZoom: config.map.initialZoom, animate: false}); first = false;
      } else if (following && !map.getBounds().pad(-0.15).contains(position(lastPosition))) {
        map.panTo(position(lastPosition), {animate: false});
      }
      layoutSites();
    },
  };
}
