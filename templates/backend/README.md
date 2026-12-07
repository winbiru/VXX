# V++ backend OOP

## Chạy

```bash
vpp ứng dụng.vi
```

Server đọc cổng từ `cấu hình.thuộc tính` (mặc định: `8080`). Sửa giá trị
`port` trước khi chạy nếu cổng đó đang được dùng.

Với cấu hình mặc định, server lắng nghe tại `http://127.0.0.1:8080`.

```bash
curl http://127.0.0.1:8080/health
```

Endpoint `/health` trả JSON boolean `true`; các path khác trả `404` với JSON `null`.

## Cấu trúc

- `ứng dụng.vi`: composition root dựng object graph; `Ứng Dụng Giao Diện Lập Trình` nhận server qua constructor.
- `cấu hình.vi`: object đọc cấu hình.
- `bộ xử lý.vi`: interface `Bộ Xử Lý Yêu Cầu` và controller.
- `bộ định tuyến.vi`: router nhận controller bằng constructor injection.
- `máy chủ.vi`: HTTP server adapter nhận router bằng constructor injection.

Luồng chính: `chính -> Máy Chủ Giao Diện Lập Trình -> Bộ Định Tuyến -> Controller`; sau khi ghép xong,
`Máy Chủ Giao Diện Lập Trình` được inject vào `Ứng Dụng Giao Diện Lập Trình` để quản lý vòng đời.
