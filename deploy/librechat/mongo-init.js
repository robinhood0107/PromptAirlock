// MongoDB 4.4의 mongo 셸과 최신 mongosh에서 같은 초기화 파일을 사용합니다.
const envValue = (name) => typeof process !== "undefined" ? process.env[name] : _getEnv(name);
const appUser = envValue("LIBRECHAT_DB_USER");
const appPassword = envValue("LIBRECHAT_DB_PASSWORD");
if (!appUser || !appPassword) {
  throw new Error("LibreChat database credentials are missing");
}
db.getSiblingDB("LibreChat").createUser({
  user: appUser,
  pwd: appPassword,
  roles: [{ role: "readWrite", db: "LibreChat" }],
});
