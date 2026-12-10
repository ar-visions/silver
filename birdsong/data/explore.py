"""Export the catalogue and import attributed Birdsong media."""

import concurrent.futures
import csv
from functools import lru_cache
import hashlib
from html import unescape
import json
import os
from pathlib import Path
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from urllib.parse import urlencode, urlsplit
from urllib.request import Request, urlopen
from urllib.error import HTTPError, URLError


GBIF = "https://api.gbif.org/v1/occurrence/search"
XC = "https://xeno-canto.org/api/3/recordings"
WIKIPEDIA = "https://en.wikipedia.org/w/api.php"
COMMONS = "https://commons.wikimedia.org/w/api.php"
AGENT = "Silver-Birdsong/0.1 (https://github.com/ar-visions/silver)"
SPECIES_BATCH = 40
CREDIT_BATCH = 10
WIKI_REQUEST_GAP = 0.4
WIKI_RETRIES = 3
wiki_lock = threading.Lock()
wiki_next = 0.0
LIMIT = 24 * 1024 * 1024
PHOTO_FILES = ("photo.jpg", "photo.json", "photo-credit.txt")
PHOTO_RECHECK_SECONDS = 30 * 86400
EXPORT_WORKERS = 3
EXPORT_REPORT_EVERY = 100


@lru_cache(maxsize=1)
def trust():
    context = ssl.create_default_context()
    for path in (Path("ssl/trust.crt"),
                 Path("/etc/ssl/certs/ca-certificates.crt"),
                 Path("/etc/pki/tls/certs/ca-bundle.crt")):
        if path.is_file():
            context.load_verify_locations(cafile=path)
    return context


def read(url, limit=LIMIT):
    if urlsplit(url).scheme != "https":
        raise ValueError("Expected a secure media URL")
    if urlsplit(url).hostname in {
        "en.wikipedia.org", "commons.wikimedia.org", "upload.wikimedia.org",
    }:
        wiki_wait()
    request = Request(url, headers={"User-Agent": AGENT})
    with urlopen(request, timeout=8, context=trust()) as response:
        if urlsplit(response.url).scheme != "https":
            raise ValueError("Expected a secure media redirect")
        data = response.read(limit + 1)
    if len(data) > limit:
        raise ValueError("Media exceeds download limit")
    return data


def request(url, **params):
    return json.loads(read(url + "?" + urlencode(params), 4 * 1024 * 1024))


def gbif_recordings(scientific):
    params = dict(scientificName=scientific, mediaType="Sound",
                  limit=250, license=["CC0_1_0", "CC_BY_4_0", "CC_BY_NC_4_0"])
    url = GBIF + "?" + urlencode(params, doseq=True)
    records = json.loads(read(url, 16 * 1024 * 1024))["results"]
    for record in records:
        if record.get("species", "").casefold() != scientific.casefold():
            continue
        for medium in record.get("media", []):
            identifier = medium.get("identifier", "")
            if medium.get("type") != "Sound" or not secure(identifier):
                continue
            label = record.get("sex", "").casefold()
            if label not in {"male", "female"}:
                continue
            yield dict(url=identifier, sex=label,
                       type="Recording",
                       by=medium.get("creator") or medium.get("rightsHolder")
                       or record.get("recordedBy") or "GBIF contributor",
                       license=medium.get("license") or record.get("license"),
                       source=f'https://www.gbif.org/occurrence/{record["key"]}')


def secure(url):
    return isinstance(url, str) and urlsplit(url).scheme == "https"


def xc(scientific, sex):
    key = os.environ.get("XENO_CANTO_API_KEY")
    if not key:
        return
    query = f'sp:"{scientific}" grp:birds'
    if sex:
        query += f" sex:{sex}"
    for row in request(XC, query=query, key=key).get("recordings", []):
        if f'{row["gen"]} {row["sp"]}'.casefold() != scientific.casefold():
            continue
        label = row.get("sex", "").strip().casefold()
        if sex and label != sex:
            continue
        url = row.get("file", "")
        if url.startswith("//"):
            url = "https:" + url
        if secure(url):
            yield dict(url=url, sex=label, type=row.get("type") or "Recording",
                       by=row.get("rec") or "Xeno-canto contributor",
                       license=row.get("lic"), source=row.get("url"))


def recordings(scientific):
    by_sex = {"male": {}, "female": {}}
    succeeded = []
    providers = [lambda: gbif_recordings(scientific)]
    if os.environ.get("XENO_CANTO_API_KEY"):
        providers.extend(lambda sex=sex: xc(scientific, sex) for sex in by_sex)
    for provider in providers:
        try:
            for track in provider():
                group = by_sex[track["sex"]]
                if len(group) < 5:
                    group.setdefault(track["url"], track)
            succeeded.append(True)
        except (OSError, ValueError, KeyError) as error:
            reason = error.reason if isinstance(error, URLError) else type(error).__name__
            print(f"Birdsong catalogue request failed: {reason}", file=sys.stderr)
            succeeded.append(False)
    return [track for group in by_sex.values() for track in group.values()], all(succeeded)


def convert(url, target, options):
    if target.exists():
        return
    with tempfile.TemporaryDirectory(dir=target.parent) as folder:
        source = Path(folder) / "download"
        output = Path(folder) / target.name
        source.write_bytes(read(url))
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error",
                        "-protocol_whitelist", "file,pipe", "-i", str(source),
                        *options, str(output)], check=True, timeout=14,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        output.replace(target)


def photo_ready(folder):
    return all((folder / name).is_file() for name in PHOTO_FILES)


def wiki_wait(delay=0):
    global wiki_next
    if delay:
        with wiki_lock:
            wiki_next = max(wiki_next, time.monotonic() + delay)
        return
    while True:
        with wiki_lock:
            now = time.monotonic()
            remaining = wiki_next - now
            if remaining <= 0:
                wiki_next = now + WIKI_REQUEST_GAP
                return
        time.sleep(remaining)


def wiki_retry(fetch):
    for attempt in range(WIKI_RETRIES):
        try:
            return fetch()
        except HTTPError as error:
            if error.code not in {429, 503} or attempt == WIKI_RETRIES - 1:
                raise
            retry_after = error.headers.get("Retry-After", "")
            delay = int(retry_after) if retry_after.isdecimal() else 5
            wiki_wait(max(delay, 5 * (attempt + 1)))


def wiki_query(url, **params):
    def fetch():
        answer = request(url, action="query", format="json", formatversion=2,
                         maxlag=5, **params)
        error = answer.get("error")
        if error:
            if error["code"] == "maxlag":
                raise HTTPError(url, 503, error["info"], {}, None)
            raise ValueError(error["info"])
        return answer["query"]
    return wiki_retry(fetch)


def batches(items, size):
    for start in range(0, len(items), size):
        yield items[start:start + size]


def names_in(response):
    return {item["from"]: item["to"]
            for group in ("normalized", "redirects")
            for item in response.get(group, []) if "tofragment" not in item}


def photo_candidates(scientific_names):
    response = wiki_query(WIKIPEDIA, prop="pageimages|pageprops",
                          ppprop="disambiguation", piprop="name",
                          pilicense="free", redirects=1,
                          titles="|".join(scientific_names))
    titles = names_in(response)
    articles = {page["title"]: page["pageimage"] for page in response["pages"]
                if "pageimage" in page
                and "disambiguation" not in page.get("pageprops", {})}
    files = {}
    for scientific in scientific_names:
        title = titles.get(scientific, scientific)
        title = titles.get(title, title)
        if title in articles:
            files[scientific] = "File:" + articles[title].replace("_", " ")
    credits = {}
    for group in batches(list(dict.fromkeys(files.values())), CREDIT_BATCH):
        response = wiki_query(COMMONS, prop="imageinfo",
                              iiprop="url|mime|extmetadata", iiurlwidth=640,
                              iiextmetadatafilter="Artist|Attribution|LicenseUrl|LicenseShortName",
                              titles="|".join(group))
        titles = names_in(response)
        pages = {page["title"]: page for page in response["pages"]}
        for title in group:
            page = pages.get(titles.get(title, title), {})
            for image in page.get("imageinfo", []):
                if image.get("mime") not in {"image/jpeg", "image/png", "image/webp"}:
                    continue
                meta = image.get("extmetadata", {})
                author = meta.get("Attribution", {}).get("value")
                author = author or meta.get("Artist", {}).get("value", "")
                author = clean(unescape(re.sub(r"<[^>]*>", "", author)))
                license_name = meta.get("LicenseShortName", {}).get("value")
                license_url = meta.get("LicenseUrl", {}).get("value")
                url = image.get("thumburl")
                source = image.get("descriptionurl")
                if secure(url) and secure(source) and license_name:
                    credits[title] = dict(url=url, by=author, source=source,
                                          license=license_url or license_name,
                                          license_name=license_name)
    return {name: credits[title] for name, title in files.items()
            if title in credits}


def picture(photo, folder):
    if photo_ready(folder):
        return "ready"
    if photo is None:
        return "no match"
    folder.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder) as scratch:
        staging = Path(scratch)
        try:
            wiki_retry(lambda: convert(
                photo["url"], staging / "photo.jpg",
                ["-frames:v", "1", "-vf",
                 "scale=800:600:force_original_aspect_ratio=decrease"]))
        except HTTPError as error:
            if error.code in {429, 503}:
                raise
            return "retry"
        except (OSError, subprocess.SubprocessError, ValueError):
            return "retry"
        save(staging / "photo.json", json.dumps(photo))
        credit = "  ·  ".join(filter(None, (photo["by"], photo["license"])))
        save(staging / "photo-credit.txt", credit)
        install_photo(staging, folder)
    return "ready"


def import_photo(scientific, folder):
    if not photo_ready(folder):
        photo = photo_candidates((scientific,)).get(scientific)
        picture(photo, folder)


def install_photo(staging, folder):
    for name in PHOTO_FILES[1:] + PHOTO_FILES[:1]:
        source = staging / name
        source.chmod(0o644)
        source.replace(folder / name)


def save(path, value):
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8",
                                    dir=path.parent, delete=False) as out:
        out.write(value)
    Path(out.name).replace(path)


def clean(value):
    return " ".join(str(value or "").split())


def species_rows(taxonomy):
    with open(taxonomy, encoding="utf-8-sig", newline="") as file:
        for row in csv.DictReader(file):
            code = row["SPECIES_CODE"]
            if row["CATEGORY"] == "species" and re.fullmatch(r"[a-z0-9]+", code):
                yield clean(row["COMMON_NAME"]), clean(row["SCIENTIFIC_NAME"]), code


def export_catalog(taxonomy, cache, destination):
    destination.mkdir(parents=True, exist_ok=True)
    rows = list(species_rows(taxonomy))
    save(destination / "catalog.tsv",
         "".join("\t".join(row) + "\n" for row in rows))
    photos = destination / "bird-photos"
    pending = []
    ready = missing = retry = 0
    now = time.time()
    for row in rows:
        _, _, code = row
        source, target = cache / code, photos / code
        if photo_ready(target):
            ready += 1
        elif photo_ready(source):
            target.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=target) as scratch:
                staging = Path(scratch)
                for name in PHOTO_FILES:
                    shutil.copyfile(source / name, staging / name)
                install_photo(staging, target)
            ready += 1
        else:
            marker = target / ".no-wikimedia-photo"
            if (marker.is_file()
                    and now - marker.stat().st_mtime < PHOTO_RECHECK_SECONDS):
                missing += 1
            else:
                pending.append(row)

    def fetch(item):
        code, photo = item
        folder = photos / code
        result = picture(photo, folder)
        if result == "no match":
            folder.mkdir(parents=True, exist_ok=True)
            save(folder / ".no-wikimedia-photo", "")
        return result

    i = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=EXPORT_WORKERS) as pool:
        for batch in batches(pending, SPECIES_BATCH):
            candidates = photo_candidates(tuple(row[1] for row in batch))
            jobs = ((code, candidates.get(scientific)) for _, scientific, code in batch)
            for result in pool.map(fetch, jobs):
                i += 1
                if result == "ready":
                    ready += 1
                elif result == "no match":
                    missing += 1
                else:
                    retry += 1
                if i % EXPORT_REPORT_EVERY == 0:
                    print(f"Birdsong photos: {i}/{len(pending)} checked, "
                          f"{ready} in shared assets", flush=True)
    print(f"Birdsong export: {ready}/{len(rows)} photos in shared assets, "
          f"{missing} without a match, {retry} to retry", flush=True)


def lookup(scientific, folder, has_photo):
    manifest = folder / "labelled-calls.json"
    with concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
        if not has_photo:
            pool.submit(import_photo, scientific, folder)
        if (manifest.exists() and (folder / "calls.tsv").exists()
                and time.time() - manifest.stat().st_mtime < 86400):
            return
        found, complete = recordings(scientific)
        tracks = {}
        for track in found:
            key = hashlib.sha256(track["url"].encode()).hexdigest()[:20]
            tracks[key] = track
        lines = ["ready" if complete else "partial"]
        for key, track in tracks.items():
            fields = (key, track["sex"], track["type"], track["by"],
                      track["license"], track["source"])
            lines.append("\t".join(map(clean, fields)))
        if complete or tracks or not manifest.exists():
            save(manifest, json.dumps(tracks))
            save(folder / "calls.tsv", "\n".join(lines) + "\n")
            if not complete:
                os.utime(manifest, (0, 0))


def export_shared(taxonomy, cache, destination):
    if os.name != "posix":
        export_catalog(taxonomy, cache, destination)
        return
    import fcntl

    destination.mkdir(parents=True, exist_ok=True)
    with (destination / ".bird-photo-export.lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            print("Birdsong export is already running.", flush=True)
            return
        export_catalog(taxonomy, cache, destination)


def main():
    mode, taxonomy, cache, code, *rest = sys.argv[1:]
    if mode == "export":
        export_shared(taxonomy, Path(cache), Path(code))
        return
    if not re.fullmatch(r"[a-z0-9]+", code):
        raise ValueError("Invalid species code")
    folder = Path(cache) / code
    folder.mkdir(parents=True, exist_ok=True)
    if mode == "play":
        key, = rest
        if not re.fullmatch(r"[a-f0-9]{20}", key):
            raise ValueError("Invalid recording ID")
        track = json.loads((folder / "labelled-calls.json").read_text())[key]
        convert(track["url"], folder / f"{key}.wav",
                ["-vn", "-t", "120", "-ac", "1", "-ar", "48000",
                 "-c:a", "pcm_s16le"])
    elif mode in {"lookup", "photo"}:
        share = Path(sys.argv[0]).absolute().parent.parent
        exported = share / "bird-photos" / code
        has_photo = photo_ready(exported)
        if mode == "photo" and has_photo:
            return
        _, scientific, _ = next(row for row in species_rows(taxonomy)
                                if row[2] == code)
        if mode == "lookup":
            lookup(scientific, folder, has_photo)
        else:
            import_photo(scientific, folder)
    else:
        raise ValueError("Invalid media action")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, StopIteration,
            subprocess.SubprocessError) as error:
        if len(sys.argv) > 1 and sys.argv[1] == "export":
            print(f"Birdsong export: {error}", file=sys.stderr)
        sys.exit(1)
