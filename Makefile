IDF_IMAGE ?= espressif/idf:v5.3.2
DOCKER_RUN = docker run --rm -v "$(CURDIR):/project" -w /project/$(1) $(IDF_IMAGE)

.PHONY: all firmware benchmarks docker-all docker-firmware docker-benchmarks clean

all: firmware benchmarks

firmware:
	cd firmware && idf.py set-target esp32 && idf.py build

benchmarks:
	cd benchmarks && idf.py set-target esp32 && idf.py build

docker-all: docker-firmware docker-benchmarks

docker-firmware:
	$(call DOCKER_RUN,firmware) bash -c "idf.py set-target esp32 && idf.py build"

docker-benchmarks:
	$(call DOCKER_RUN,benchmarks) bash -c "idf.py set-target esp32 && idf.py build"

clean:
	rm -rf firmware/build firmware/sdkconfig firmware/sdkconfig.old
	rm -rf benchmarks/build benchmarks/sdkconfig benchmarks/sdkconfig.old