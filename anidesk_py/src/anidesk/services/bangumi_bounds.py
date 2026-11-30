"""Display-only completion bounds, independent of AniList matching."""
from datetime import date, timedelta


def valid_date(value):
    try:
        return date.fromisoformat(str(value))
    except ValueError:
        return None


def fetch_bound(client, subject_id):
    response = client.get(f"https://api.bgm.tv/v0/subjects/{subject_id}")
    response.raise_for_status()
    subject = response.json()
    # total_episodes counts database rows, including extras. Only eps is the
    # declared episode count; never mistake the latest listed episode for final.
    total = subject.get("eps")
    if type(total) is not int or total <= 0:
        return {"end": "", "note": ""}
    episodes = []
    offset = 0
    while True:
        response = client.get("https://api.bgm.tv/v0/episodes", params={
            "subject_id": subject_id, "type": 0, "limit": 100, "offset": offset})
        response.raise_for_status()
        payload = response.json()
        rows = payload["data"]
        if not isinstance(rows, list):
            raise ValueError("无效的 Bangumi 章节数据")
        episodes.extend(rows)
        offset += len(rows)
        if not rows or offset >= payload["total"]:
            break
        if offset > 10000:
            raise ValueError("Bangumi 章节分页过多")
    dated = []
    for episode in episodes:
        number = episode.get("sort")
        day = valid_date(episode.get("airdate"))
        if episode.get("type") == 0 and type(number) in (int, float) and number == int(number) and 1 <= number <= total and day:
            dated.append((int(number), day))
    final = [day for number, day in dated if number == total]
    if final:
        return {"end": max(final).isoformat(), "note": "Bangumi 末集日期"}
    start = valid_date(subject.get("date"))
    if start:
        dated.append((1, start))
    if dated and subject.get("platform") == "TV":
        number, day = max(dated)
        end = day + timedelta(weeks=total - number)
        return {"end": end.isoformat(), "note": f"预计结束（Bangumi 共 {total} 集，按周推算，停播时以更新资料为准）"}
    return {"end": "", "note": ""}
